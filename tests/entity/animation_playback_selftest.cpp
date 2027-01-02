#include "client/systems/attachable/Animation.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "util/FileIo.hpp"
#include "util/JsonValue.hpp"

#include "../support/TestData.hpp"
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace perlin;
using namespace perlin::attachable;

namespace {
    constexpr double kFrame = 1.0 / 240.0;

    struct Host : molang::Host {
        double animTime = 0, delta = 0;
        bool all = false, any = false;

        bool Query(const std::string& name, const molang::Args&, molang::Value& out) override {
            if (name == "anim_time")
                out = molang::Value::Num(animTime);
            else if (name == "delta_time")
                out = molang::Value::Num(delta);
            else if (name == "all_animations_finished")
                out = molang::Value::Num(all);
            else if (name == "any_animation_finished")
                out = molang::Value::Num(any);
            else
                return false;
            return true;
        }
    };

    // Short names are the full ids here.
    struct Actor {
        AnimationLibrary library;
        Host host;
        molang::Scope scope;
        Playback playback;
        Pose pose;
        std::vector<std::string> effects;
        double now = 0;
        uint64_t source = 0;

        explicit Actor(const std::string& animations, const std::string& controllers = "") {
            library.LoadAnimations("{\"animations\":{" + animations + "}}");
            library.LoadControllers("{\"animation_controllers\":{" + controllers + "}}");
            scope.host = &host;
        }

        Playable find(const std::string& name) const {
            return {library.Find(name), library.FindController(name)};
        }

        const Pose& frame(const std::string& name, double delta, float weight = 1.0f) {
            now += delta;
            host.delta = delta;
            pose.clear();
            PlaybackFrame frame{scope,
                                delta,
                                host.animTime,
                                host.all,
                                host.any,
                                [this](const std::string& child) {
                                    return find(child);
                                },
                                [this](const ParticleCue& cue) {
                                    effects.push_back(cue.effect);
                                },
                                source};
            playback.Play(find(name), frame, weight, pose);
            return pose;
        }

        void set(const char* variable, double value) {
            scope.variables[variable] = molang::Value::Num(value);
        }
    };

    float turn(const Pose& pose, const char* bone = "arm") {
        const auto found = pose.find(bone);
        return found == pose.end() ? 0.0f : found->second.rotation.x;
    }

    std::string ramp(const char* id, const char* extra) {
        return std::string("\"") + id + "\":{" + extra +
               R"("bones":{"arm":{"rotation":{"0":[0,0,0],"1":[10,0,0]}}}})";
    }
}

TEST(Pose, FindsBonesLikeAMap) {
    std::mt19937 random(11);
    const char* parts[] = {
        "", "arm", "leg", "left", "right", "leftarmclothing", "a_very_long_name_of_a_bone_"};
    for (int round = 0; round < 50; ++round) {
        Pose pose;
        std::map<std::string, float> expected;
        BoneXform& first = pose["first"];
        for (int i = 0; i < 400; ++i) {
            const std::string name =
                std::string(parts[random() % 7]) + parts[random() % 7] + std::to_string(random() % 12);
            if (random() % 5 == 0) {
                pose.erase(name);
                expected.erase(name);
            } else {
                pose[name].rotation.x += static_cast<float>(i);
                expected[name] += static_cast<float>(i);
            }
            EXPECT_EQ(pose.contains(name), expected.contains(name)) << name;
        }
        EXPECT_EQ(&first, &pose["first"]);
        pose.erase("first");
        size_t bones = 0;
        for (const auto& [name, transform] : pose) {
            ++bones;
            EXPECT_EQ(transform.rotation.x, expected.at(name)) << name;
        }
        EXPECT_EQ(bones, expected.size());
    }
}

TEST(Pose, ForgetsTheActorBefore) {
    Pose pose;
    for (const char* bone : {"head", "body", "tail"}) {
        pose[bone] = {glm::vec3(1), glm::vec3(2), glm::vec3(3), true};
    }
    pose.clear();
    EXPECT_TRUE(pose.empty());
    EXPECT_FALSE(pose.contains("head"));
    EXPECT_EQ(pose.find("tail"), pose.end());

    const BoneXform& wing = pose["wing"];
    EXPECT_EQ(wing.position, glm::vec3(0));
    EXPECT_EQ(wing.rotation, glm::vec3(0));
    EXPECT_EQ(wing.scale, glm::vec3(1));
    EXPECT_FALSE(wing.entityRelativeRotation);
    Pose larger;
    for (const char* bone : {"a", "b", "c", "d"}) {
        larger[bone].position.x = 9;
    }
    larger = pose;
    for (const Pose& copy : {pose, larger}) {
        EXPECT_EQ(std::distance(copy.begin(), copy.end()), 1);
        EXPECT_TRUE(copy.contains("wing"));
        EXPECT_FALSE(copy.contains("b"));
    }
}

TEST(AnimationPlayback, CurvesGoStraightOnAtBothEnds) {
    Actor actor(R"("two":{"bones":{"arm":{"rotation":{
            "0":{"post":[0,0,0],"lerp_mode":"catmullrom"},"1":{"post":[10,0,0],"lerp_mode":"catmullrom"}}}}},
        "four":{"bones":{"arm":{"rotation":{
            "0":{"post":[0,0,0],"lerp_mode":"catmullrom"},"1":{"post":[10,0,0],"lerp_mode":"catmullrom"},
            "3":{"pre":[99,0,0],"post":[-5,0,0],"lerp_mode":"catmullrom"},"4":[20,0,0]}}}})");
    const Channel& two = actor.library.Find("two")->bones.at("arm").rotation;
    const Channel& four = actor.library.Find("four")->bones.at("arm").rotation;
    const float points[] = {-10, 0, 10, -5, 20, 45};
    const float times[] = {0, 1, 3, 4};
    for (int i = 0; i <= 960; ++i) {
        const float time = static_cast<float>(i * kFrame);
        if (time <= 1)
            EXPECT_NEAR(two.Eval(actor.scope, time).x, 10 * time, 1e-4f) << time;
        const int k = time < 1 ? 0 : time < 3 ? 1 : 2;
        const float t = (time - times[k]) / (times[k + 1] - times[k]);
        const float* p = points + k;
        const float curve =
            p[1] + 0.5f * t *
                       (p[2] - p[0] +
                        t * (2 * p[0] - 5 * p[1] + 4 * p[2] - p[3] + t * (3 * (p[1] - p[2]) + p[3] - p[0])));
        EXPECT_NEAR(four.Eval(actor.scope, time).x, curve, 1e-3f) << time;
    }
}

TEST(AnimationPlayback, TheNextKeySeesTheShareOfTheKeyBefore) {
    Actor actor(
        R"("t":{"loop":true,"bones":{"arm":{"rotation":{"0":["20 - this",0,0],"1":["60 - this",0,0]}}}})");
    for (int i = 0; i < 240; ++i) {
        const float t = static_cast<float>(i * kFrame);
        Pose pose;
        pose["arm"].rotation.x = 8;
        Apply(*actor.library.Find("t"), actor.scope, t, 1, pose);
        const float first = 8 + (20 - 8) * (1 - t);
        EXPECT_NEAR(turn(pose), first + (60 - first) * t, 1e-3f) << t;
    }
}

TEST(AnimationPlayback, EqualScriptsStillReadTheirOwnAxis) {
    Actor actor(R"("t":{"loop":true,"bones":{"arm":{"position":["-this","-this","-this"]}}})");
    Pose pose;
    pose["arm"].position = {1, 2, 3};
    Apply(*actor.library.Find("t"), actor.scope, 0, 1, pose);
    EXPECT_EQ(pose["arm"].position, glm::vec3(0.0f));
}

TEST(AnimationPlayback, NumbersMoveLikeExpressions) {
    // The second clip reads the same numbers from expressions.
    const auto clip = [](const char* id, const char* open, const char* close) {
        const auto value = [&](const char* number) {
            return std::string(open) + number + close;
        };
        return std::string("\"") + id + R"(":{"loop":true,"bones":{"arm":{"rotation":{"0":[)" + value("3") +
               "," + value("-4.5") + R"(,0],"0.4":{"lerp_mode":"catmullrom","pre":[1,2,3],"post":[)" +
               value("20") + R"(,0,7]},"0.9":[5,5,)" + value("-60") + R"(],"1":[0,1,2]},"position":[)" +
               value("8") + R"(,1,2]},"leg":{"scale":)" + value("2") + R"(,"position":{"0.2":[1,0,)" +
               value("6") + R"(],"0.7":[4,4,4]}}}})";
    };
    Actor numbers(clip("move", "", ""));
    Actor expressions(clip("move", "\"v.none + ", "\""));
    for (Actor* actor : {&numbers, &expressions}) {
        actor->set("none", 0);
    }
    for (int i = 0; i < 40; ++i) {
        const Pose& a = numbers.frame("move", 0.037, 0.8f);
        const Pose& b = expressions.frame("move", 0.037, 0.8f);
        for (const char* bone : {"arm", "leg"}) {
            EXPECT_EQ(a.at(bone).rotation, b.at(bone).rotation) << i;
            EXPECT_EQ(a.at(bone).position, b.at(bone).position) << i;
            EXPECT_EQ(a.at(bone).scale, b.at(bone).scale) << i;
        }
        EXPECT_EQ(numbers.scope.thisValue, expressions.scope.thisValue) << i;
    }
}

TEST(AnimationPlayback, LoopModes) {
    Actor once(ramp("clip", ""));
    Actor hold(ramp("clip", R"("loop":"hold_on_last_frame",)"));
    Actor loop(ramp("clip", R"("loop":true,)"));
    for (int i = 1; i <= 720; ++i) {
        const double time = i * kFrame;
        once.frame("clip", kFrame);
        hold.frame("clip", kFrame);
        loop.frame("clip", kFrame);
        if (std::abs(time - std::round(time)) < 1e-6)
            continue;
        EXPECT_EQ(once.pose.contains("arm"), time < 1) << time;
        EXPECT_NEAR(turn(once.pose), time < 1 ? 10 * time : 0, 1e-3) << time;
        EXPECT_NEAR(turn(hold.pose), 10 * std::min(time, 1.0), 1e-3) << time;
        EXPECT_NEAR(turn(loop.pose), 10 * std::fmod(time, 1.0), 1e-3) << time;
        for (const Actor* actor : {&once, &hold, &loop})
            EXPECT_EQ(actor->playback.Finished(), time > 1) << time;
    }
}

TEST(AnimationPlayback, ClipsWithoutLengthFinishAtOnce) {
    for (const char* loop : {"false", "true", "\"hold_on_last_frame\""}) {
        Actor actor(std::string(R"("pose":{"loop":)") + loop + R"(,"bones":{"arm":{"rotation":[10,0,0]}}})");
        for (const double delta : {0.001, 0.013, 0.05, 0.2}) {
            actor.frame("pose", delta);
            EXPECT_TRUE(actor.playback.Finished()) << loop;
            EXPECT_EQ(turn(actor.pose), std::string(loop) == "false" ? 0 : 10) << loop;
        }
    }
}

TEST(AnimationPlayback, StartDelayIsWaitedOnce) {
    Actor actor(ramp("clip", R"("loop":true,"start_delay":"v.asked = (v.asked ?? 0) + 1; return 0.5;",)"));
    for (int i = 1; i <= 600; ++i) {
        const double time = i / 100.0;
        actor.frame("clip", 0.01);
        if (time < 0.495)
            EXPECT_FALSE(actor.pose.contains("arm")) << time;
        else if (const double shown = std::fmod(time - 0.5, 1.0); shown > 0.005 && shown < 0.995)
            EXPECT_NEAR(turn(actor.pose), 10 * shown, 1e-2) << time;
    }
    EXPECT_EQ(actor.scope.variables["asked"].n, 1);
}

TEST(AnimationPlayback, CustomTimeAdvancesFromTheClip) {
    Actor actor(ramp("clip", R"("loop":true,"anim_time_update":"query.anim_time + 2 * query.delta_time",)"));
    for (int i = 1; i <= 240; ++i) {
        actor.frame("clip", kFrame);
        actor.frame("clip", 0);
        const double shown = std::fmod(2 * i * kFrame, 1.0);
        if (shown > 1e-3)
            EXPECT_NEAR(turn(actor.pose), 10 * shown, 1e-2) << i;
    }
}

TEST(AnimationPlayback, WeightsAndPauses) {
    Actor actor(ramp("clip", R"("loop":"hold_on_last_frame","blend_weight":0.5,)"));
    for (int i = 0; i < 60; ++i)
        actor.frame("clip", kFrame, 0.5f);
    EXPECT_NEAR(turn(actor.pose), 0.25 * 10 * 0.25, 1e-3);
    for (const float weight : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()}) {
        actor.frame("clip", 0.3, weight);
        EXPECT_TRUE(actor.pose.empty());
    }
    actor.frame("clip", kFrame, 1);
    EXPECT_NEAR(turn(actor.pose), 0.5 * 10 * (0.25 + kFrame), 1e-3);
}

TEST(AnimationPlayback, LengthComesFromTheKeysAndEvents) {
    Actor actor(R"("keys":{"bones":{"arm":{"rotation":{"0":[0,0,0],"2.5":[1,0,0]}}}},
        "events":{"timeline":{"3":"/say"},"particle_effects":{"9":{"effect":"x"}}},
        "given":{"animation_length":1,"bones":{"arm":{"rotation":{"0":[0,0,0],"2":[1,0,0],"3":[2,0,0]}}}},
        "one":{"animation_length":1,"bones":{"arm":{"rotation":{"2":[1,0,0]}}}})");
    EXPECT_EQ(actor.library.Find("keys")->length, 2.5f);
    EXPECT_EQ(actor.library.Find("events")->length, 3.0f);
    EXPECT_EQ(actor.library.Find("given")->length, 2.0f);
    EXPECT_EQ(actor.library.Find("one")->length, 1.0f);
}

TEST(AnimationPlayback, TimelinesRunTheirScriptsOnce) {
    Actor actor(R"("swing":{"animation_length":0.05,"timeline":{"0.0":"v.swings = (v.swings ?? 0) + 1;",
        "0.04":["v.ends = (v.ends ?? 0) + 1;","/say v.swings = 9;","@s swing_done"]}},
        "step":{"loop":true,"animation_length":1,"timeline":{"0.5":"v.steps = (v.steps ?? 0) + 1;"}})");
    const auto play = [&](Playback& playback, const char* clip, double delta) {
        PlaybackFrame frame{actor.scope, delta, actor.host.animTime, actor.host.all, actor.host.any};
        playback.Play({actor.library.Find(clip), nullptr}, frame, 1, actor.pose);
    };
    const auto value = [&](const char* name) {
        return actor.scope.variables.Number(molang::Intern(name));
    };
    Playback swing;
    play(swing, "swing", 0);
    EXPECT_EQ(value("swings"), 1);
    EXPECT_EQ(value("ends"), 0);
    play(swing, "swing", 0);
    EXPECT_EQ(value("swings"), 1) << "a frame that is evaluated again runs nothing again";
    for (int i = 0; i < 5; ++i)
        play(swing, "swing", 0.2);
    EXPECT_EQ(value("swings"), 1);
    EXPECT_EQ(value("ends"), 1) << "a long frame skips no script";
    swing.Restart();
    play(swing, "swing", 0.2);
    EXPECT_EQ(value("swings"), 2);
    EXPECT_EQ(value("ends"), 2);
    Playback step;
    for (int i = 0; i < 32; ++i)
        play(step, "step", 0.125);
    EXPECT_EQ(value("steps"), 4) << "once in every pass";
}

TEST(AnimationPlayback, TurnsAroundOneAxisAfterTheOther) {
    Actor actor(
        R"("t":{"loop":true,"bones":{"arm":{"rotation":[{"y":"180 - this"},{"x":"v.pitch"},{"y":"v.roll"}]}}})");
    for (int i = 0; i <= 720; ++i) {
        actor.set("pitch", i * 0.5 - 180);
        actor.set("roll", i * 1.5);
        Pose pose;
        pose["arm"].rotation = {25, 10, -5};
        Apply(*actor.library.Find("t"), actor.scope, 0, 1, pose);
        const glm::mat4 expected = EulerZYX({25, 10, -5}) * EulerZYX({0, 180 - 25, 0}) *
                                   EulerZYX({i * 0.5f - 180, 0, 0}) * EulerZYX({0, i * 1.5f, 0});
        const glm::mat4 actual = EulerZYX(pose.at("arm").rotation);
        for (int c = 0; c < 3; ++c)
            EXPECT_LT(glm::length(expected[c] - actual[c]), 2e-3f) << i;
    }
}

TEST(AnimationPlayback, OneChangeOfStateInAFrame) {
    Actor actor("", R"("c":{"initial_state":"a","states":{
        "a":{"on_entry":["v.log = 1;"],"on_exit":["v.log = v.log * 10 + 2; v.left = q.state_time;"],
             "transitions":[{"nowhere":"1"},{"b":"1"},{"c":"1"}]},
        "b":{"on_entry":["v.log = v.log * 10 + 3;"],"particle_effects":[{"effect":"puff"}],
             "transitions":[{"c":"q.state_time >= 0.5"}]},
        "c":{"on_entry":["v.log = v.log * 10 + 4;"]}}})");
    actor.frame("c", 0.1);
    EXPECT_EQ(actor.playback.State(), "a");
    actor.frame("c", 0);
    EXPECT_EQ(actor.playback.State(), "a");
    actor.frame("c", 0.1);
    EXPECT_EQ(actor.playback.State(), "b");
    EXPECT_EQ(actor.scope.variables["log"].n, 123);
    EXPECT_EQ(actor.scope.variables["left"].n, static_cast<double>(0.1f));
    EXPECT_EQ(actor.effects, std::vector<std::string>{"puff"});
    actor.frame("c", 0.3);
    EXPECT_EQ(actor.playback.State(), "b");
    actor.frame("c", 0.3);
    EXPECT_EQ(actor.playback.State(), "c");
    EXPECT_EQ(actor.scope.variables["log"].n, 1234);
}

TEST(AnimationPlayback, FollowsAControllerThatWasReadAgain) {
    Actor actor(R"("one":{"loop":true,"bones":{"arm":{"rotation":[10,0,0]}}},
        "two":{"loop":true,"bones":{"arm":{"rotation":[20,0,0]}}})",
                R"("c":{"states":{"default":{"animations":["one"]}}})");
    actor.source = 1;
    EXPECT_EQ(turn(actor.frame("c", kFrame)), 10);
    EXPECT_EQ(turn(actor.frame("c", kFrame)), 10);
    actor.library.LoadControllers(
        R"({"animation_controllers":{"c":{"states":{"default":{"animations":["one","two"]}}}}})");
    EXPECT_EQ(turn(actor.frame("c", kFrame)), 30);
    actor.library.LoadControllers(R"({"animation_controllers":{"c":{"states":{"other":{}}}}})");
    EXPECT_TRUE(actor.frame("c", kFrame).empty());
}

TEST(AnimationPlayback, LoopsCountAsFinishedAfterOnePass) {
    const std::string clips =
        ramp("grazing", R"("loop":true,)") + "," + ramp("long", R"("loop":true,"animation_length":2,)");
    Actor sheep(clips, R"("c":{"states":{
        "default":{"transitions":[{"grazing":"v.hungry"}]},
        "grazing":{"animations":["grazing",{"long":"0"}],"transitions":[{"default":"q.any_animation_finished"}]}}})");
    Actor golem(clips, R"("c":{"states":{
        "default":{"animations":["grazing","long","missing"],"transitions":[{"empty":"q.all_animations_finished"}]},
        "empty":{"transitions":[{"end":"q.all_animations_finished && !q.any_animation_finished"}]},"end":{}}})");
    sheep.set("hungry", 1);
    sheep.frame("c", 0.05);
    for (int i = 0; i < 20; ++i) {
        sheep.frame("c", 0.05);
        EXPECT_EQ(sheep.playback.State(), "grazing") << i;
    }
    sheep.set("hungry", 0);
    sheep.frame("c", 0.05);
    sheep.frame("c", 0.05);
    EXPECT_EQ(sheep.playback.State(), "default");
    double left = 0;
    for (int i = 0; i < 60 && golem.playback.State() != "end"; ++i) {
        golem.frame("c", 0.05);
        if (!left && golem.playback.State() == "empty")
            left = golem.now;
    }
    EXPECT_NEAR(left, 2.05, 0.051);
    EXPECT_EQ(golem.playback.State(), "end");
}

TEST(AnimationPlayback, TheStateBeforeMovesOnWhileItFades) {
    Actor actor(
        R"("walk":{"loop":true,"bones":{"arm":{"rotation":["40 * math.sin(360 * q.anim_time) ",0,0]}}},
                   "rest":{"loop":true,"bones":{"arm":{"rotation":[15,0,0]}}})",
        R"("c":{"states":{
        "default":{"animations":["walk"],"blend_transition":0.4,"transitions":[{"rest":"v.stop"}]},
        "rest":{"animations":["rest"],"blend_transition":{"0.1":0.8,"0.3":0},"transitions":[{"default":"!v.stop"}]}}})");
    const auto walk = [](double time) {
        return 40 * std::sin(2 * 3.14159265358979 * time);
    };
    actor.set("stop", 0);
    double time = 0, stopped = 0;
    float last = 0;
    const auto step = [&] {
        actor.frame("c", kFrame);
        time += kFrame;
        EXPECT_LT(std::abs(turn(actor.pose) - last), 1.6f) << time;
        last = turn(actor.pose);
    };
    for (int i = 0; i < 100; ++i)
        step();
    EXPECT_NEAR(last, walk(time), 1e-2);
    actor.set("stop", 1);
    for (int i = 1; i <= 240; ++i) {
        step();
        stopped = i * kFrame;
        const double share = std::max(0.0, 1 - stopped / 0.4);
        EXPECT_NEAR(last, walk(time) * share + 15 * (1 - share), 1e-2) << stopped;
    }
    actor.set("stop", 0);
    for (int i = 1; i <= 240; ++i) {
        step();
        const double back = i * kFrame;
        const double share = back < 0.1 ? 1 - 2 * back : std::max(0.0, 0.8 - 4 * (back - 0.1));
        EXPECT_NEAR(last, 15 * share + walk(back) * (1 - share), 1e-2) << back;
    }
}

TEST(AnimationPlayback, ChangingBackDuringAFade) {
    Actor actor(R"("a":{"loop":true,"bones":{"arm":{"rotation":[10,0,0]}}},
                   "b":{"loop":true,"bones":{"arm":{"rotation":[30,0,0]},"leg":{"position":[4,0,0]}}})",
                R"("c":{"states":{
        "default":{"animations":["a"],"blend_transition":0.5,"transitions":[{"b":"v.b"}]},
        "b":{"animations":["b"],"blend_transition":0.5,"transitions":[{"default":"!v.b"}]}}})");
    actor.set("b", 0);
    actor.frame("c", kFrame);
    actor.set("b", 1);
    for (int i = 0; i < 60; ++i)
        actor.frame("c", kFrame);
    EXPECT_NEAR(turn(actor.pose), 20, 1e-3);
    actor.set("b", 0);
    for (int i = 1; i <= 240; ++i) {
        actor.frame("c", kFrame);
        const double share = std::max(0.0, 1 - i * kFrame / 0.5);
        EXPECT_NEAR(turn(actor.pose), 30 * share + 10 * (1 - share), 1e-2) << i;
    }
    EXPECT_FALSE(actor.pose.contains("leg"));
}

TEST(AnimationPlayback, FadesTurnTheShortWay) {
    Actor actor(R"("a":{"loop":true,"bones":{"arm":{"rotation":[170,0,0]}}},
                   "b":{"loop":true,"bones":{"arm":{"rotation":[-170,0,0],"scale":3}}})",
                R"("c":{"states":{
        "default":{"animations":["a"],"blend_transition":0.2,"blend_via_shortest_path":true,"transitions":[{"b":"1"}]},
        "b":{"animations":["b"]}}})");
    actor.frame("c", kFrame);
    for (int i = 1; i <= 96; ++i) {
        actor.frame("c", kFrame);
        const double amount = std::min(1.0, i * kFrame / 0.2);
        const double angle = std::remainder(turn(actor.pose) - (170 + 20 * amount), 360);
        EXPECT_NEAR(angle, 0, 1e-2) << i;
        EXPECT_NEAR(actor.pose.at("arm").scale.x, 1 + 2 * amount, 1e-2) << i;
    }
}

TEST(AnimationPlayback, NestedControllersKeepTheirStateAndStartItAgain) {
    Actor actor(ramp("clip", R"("loop":"hold_on_last_frame",)"), R"(
        "inner":{"states":{"default":{"transitions":[{"up":"1"}]},"up":{"animations":["clip"]}}},
        "outer":{"states":{
            "default":{"animations":["inner"],"transitions":[{"away":"v.away"}]},
            "away":{"transitions":[{"default":"!v.away"}]}}})");
    actor.set("away", 0);
    for (int i = 0; i < 12; ++i)
        actor.frame("outer", 0.05);
    EXPECT_NEAR(turn(actor.pose), 5.5, 1e-3);
    actor.set("away", 1);
    actor.frame("outer", 0.05);
    EXPECT_TRUE(actor.pose.empty());
    actor.set("away", 0);
    actor.frame("outer", 0.05);
    EXPECT_NEAR(turn(actor.pose), 0.5, 1e-3);
}

TEST(AnimationPlayback, TheFrameRateDoesNotChangeTheMovement) {
    const std::string clips =
        ramp("up", R"("loop":"hold_on_last_frame",)") + "," + ramp("spin", R"("loop":true,)");
    const std::string controller = R"("c":{"states":{
        "default":{"animations":["spin"],"blend_transition":0.3,"transitions":[{"up":"q.state_time >= 0.7"}]},
        "up":{"animations":["up"],"blend_transition":0.3,"transitions":[{"default":"q.all_animations_finished"}]}}})";
    Actor reference(clips, controller);
    std::vector<float> samples;
    for (int i = 0; i < 2400; ++i)
        samples.push_back(turn(reference.frame("c", 0.002)));
    for (const std::vector<double>& pattern :
         {std::vector<double>{0.05}, {1.0 / 60}, {0.004, 0.03, 0.0, 0.011}, {0.1, 0.002}}) {
        Actor actor(clips, controller);
        for (size_t i = 0; actor.now < 1.5; ++i) {
            const double delta = pattern[i % pattern.size()];
            const float before = turn(actor.pose);
            actor.frame("c", delta);
            EXPECT_TRUE(std::isfinite(turn(actor.pose)));
            if (delta == 0)
                EXPECT_EQ(turn(actor.pose), before);
            if (actor.now < 0.69) {
                const auto at = static_cast<size_t>(std::lround(actor.now / 0.002)) - 1;
                EXPECT_NEAR(turn(actor.pose), samples.at(at), 0.03) << actor.now;
            }
        }
        EXPECT_EQ(actor.playback.State(), "up");
    }
}

TEST(AnimationPlayback, VanillaPackLoadsWhole) {
    const std::string root = test::vanillaPack();
    if (root.empty())
        GTEST_SKIP() << "set PERLIN_VANILLA_PACK to the extracted vanilla resource pack";
    AnimationLibrary library;
    std::vector<json::Value> documents;
    for (const char* folder : {"/animations", "/animation_controllers"}) {
        if (!std::filesystem::exists(root + folder))
            continue;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root + folder)) {
            if (entry.path().extension() != ".json")
                continue;
            const std::string text = file::Read(entry.path());
            std::string error;
            ASSERT_TRUE(json::Value::Parse(text, documents.emplace_back(), error)) << entry.path() << error;
            AnimationLibrary alone;
            alone.LoadAnimations(text);
            alone.LoadControllers(text);
            library.LoadAnimations(text);
            library.LoadControllers(text);
            const auto whole = [](const Vec3Expr& value) {
                return value.present &&
                       (!value.expressions || std::ranges::all_of(*value.expressions, [](const auto& e) {
                           return e && e->Ok();
                       }));
            };
            if (const auto* list = documents.back().Find("animations"))
                for (const auto& [id, source] : list->ObjectOrEmpty()) {
                    const Animation* animation = alone.Find(id);
                    ASSERT_TRUE(animation) << id;
                    for (const auto& expr :
                         {animation->animTimeUpdate, animation->blendWeight, animation->startDelay})
                        EXPECT_TRUE(!expr || expr->Ok()) << id;
                    const auto* bones = source.Find("bones");
                    if (!bones)
                        continue;
                    EXPECT_LE(animation->bones.size(), bones->ObjectOrEmpty().size()) << id;
                    for (const auto& [name, parts] : bones->ObjectOrEmpty()) {
                        std::string lower = name;
                        std::ranges::transform(lower, lower.begin(), [](unsigned char c) {
                            return static_cast<char>(std::tolower(c));
                        });
                        const BoneAnimation& bone = animation->bones.at(lower);
                        for (const auto& [part, channel] : {std::pair{"rotation", &bone.rotation},
                                                            {"position", &bone.position},
                                                            {"scale", &bone.scale}}) {
                            const auto* data = parts.Find(part);
                            if (!data)
                                continue;
                            if (channel == &bone.rotation && !bone.turns.empty()) {
                                EXPECT_EQ(bone.turns.size(), data->ArrayOrEmpty().size()) << id;
                                continue;
                            }
                            ASSERT_TRUE(channel->present) << id << " " << name << " " << part;
                            EXPECT_EQ(channel->keys.size(), data->ObjectOrEmpty().size()) << id;
                            EXPECT_TRUE(!channel->keys.empty() || whole(channel->constant))
                                << id << " " << name;
                            for (const Keyframe& key : channel->keys)
                                EXPECT_TRUE(whole(key.pre) && whole(key.post)) << id << " " << name;
                        }
                    }
                }
            if (const auto* list = documents.back().Find("animation_controllers"))
                for (const auto& [id, source] : list->ObjectOrEmpty()) {
                    const auto* controller = alone.FindController(id);
                    ASSERT_TRUE(controller) << id;
                    EXPECT_TRUE(controller->states.contains(controller->initial)) << id;
                    for (const auto& [name, state] : source.Find("states")->ObjectOrEmpty()) {
                        const auto& loaded = controller->states.at(name);
                        const auto count = [&](const char* key) {
                            size_t entries = 0;
                            if (const auto* list = state.Find(key))
                                for (const auto& entry : list->ArrayOrEmpty())
                                    entries += entry.IsObject() ? entry.ObjectOrEmpty().size() : 1;
                            return entries;
                        };
                        EXPECT_EQ(loaded.animations.size(), count("animations")) << id << " " << name;
                        EXPECT_EQ(loaded.transitions.size(), count("transitions")) << id << " " << name;
                        for (const auto& [target, condition] : loaded.transitions)
                            EXPECT_TRUE(controller->states.contains(target) && condition && condition->Ok())
                                << id << " " << name << " " << target;
                        for (const auto& [target, weight] : loaded.animations)
                            EXPECT_TRUE(!weight || weight->Ok()) << id << " " << name << " " << target;
                    }
                }
        }
    }
    // Every clip stays finite from its start until after its second pass.
    Actor actor("");
    actor.library = library;
    for (const json::Value& document : documents)
        if (const auto* list = document.Find("animations"))
            for (const auto& [id, source] : list->ObjectOrEmpty()) {
                actor.playback = {};
                const double end = std::min(actor.library.Find(id)->length, 8.0f) * 2 + 0.2;
                for (double time = 0; time < end; time += 1.0 / 60)
                    for (const auto& [bone, x] : actor.frame(id, 1.0 / 60))
                        for (int axis = 0; axis < 3; ++axis)
                            ASSERT_TRUE(std::isfinite(x.position[axis]) && std::isfinite(x.rotation[axis]) &&
                                        std::isfinite(x.scale[axis]))
                                << id << " " << bone << " " << time;
            }
}
