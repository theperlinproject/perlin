#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/entity/ServerAnimationPlayer.hpp"
#include "../support/TestData.hpp"
#include "../support/VanillaPlayer.hpp"

#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace perlin;
using namespace perlin::entity;
using attachable::Pose;

namespace {
    constexpr const char* clips = R"({"animations": {
        "animation.test.Raise": {"animation_length": 1, "bones": {"RightArm": {
            "rotation": {"0": [0, 0, 0], "1": [-90, 0, 0]}, "position": {"0": [0, 0, 0], "1": [0, 4, 0]}}}},
        "animation.test.hold": {"loop": "hold_on_last_frame", "animation_length": 0.5, "bones": {
            "rightarm": {"rotation": {"0": [0, 0, 0], "0.5": [0, 0, 200]}},
            "head": {"scale": {"0": 1, "0.5": 2}}}},
        "animation.test.spin": {"loop": true, "animation_length": 1, "bones": {"body": {
            "rotation": {"0": [0, 0, 0], "1": [0, 360, 0]}}}},
        "animation.test.replace": {"loop": true, "override_previous_animation": true, "bones": {
            "rightarm": {"rotation": [10, 0, 0]}}},
        "animation.test.swing": {"animation_length": 0.05,
            "timeline": {"0.0": "v.swings = (v.swings ?? 0) + 1;"}},
        "animation.test.tilt": {"loop": true, "bones": {"rightarm": {"rotation": ["v.tilt", 5, 0]}}}
    }})";

    // One actor with a pose of its own, which moves on while the clips play.
    class Stage : public testing::Test {
    protected:
        Entity e;
        EntityHost host;
        molang::Scope scope;
        attachable::AnimationLibrary library;
        const std::map<std::string, std::string> aliases{{"tilt", "animation.test.tilt"}};
        ServerAnimations requests;
        ServerAnimationPlayer player;
        double now = 5, last = 5;
        bool posed = false;

        void SetUp() override {
            library.LoadAnimations(clips);
            host.e = &e;
            scope.host = &host;
        }

        void send(const std::string& clip, const std::string& controller = "", float fade = 0,
                  const std::string& next = "default",
                  const std::string& stop = "query.any_animation_finished") {
            requests.push_back(std::make_shared<const ServerAnimation>(
                ServerAnimation{clip, controller, next, molang::Expr::Parse(stop), fade}));
        }

        Pose base() const {
            Pose pose;
            pose["rightarm"].rotation = {float(30 * std::sin(now)), 1, 2};
            return pose;
        }

        Pose sample() {
            auto pose = base();
            attachable::PlaybackFrame frame{scope, now - last, host.animTime, host.allFinished,
                                            host.anyFinished};
            last = now;
            posed = player.play(requests,
                                {aliases,
                                 [&](const std::string& id) {
                                     return library.Find(id);
                                 }},
                                frame, pose);
            return pose;
        }

        // What the clips add to the actor's own pose.
        attachable::BoneXform added(const char* bone) {
            auto pose = sample(), own = base();
            auto out = pose[bone];
            out.position -= own[bone].position;
            out.rotation -= own[bone].rotation;
            return out;
        }

        // Calls `check` with the time since the start, at an even and then at a very uneven frame rate.
        template <class Check> void run(double seconds, const Check& check) {
            const double start = now;
            constexpr std::array uneven{0.004, 0.05, 0.001, 0.031, 0.012};
            for (int frame = 0; now - start < seconds && !HasFatalFailure(); ++frame) {
                check(now - start);
                now += frame % 100 < 70 ? 1.0 / 240 : uneven[frame % uneven.size()];
            }
            now = start + seconds;
        }
    };

    // The end of a clip is seen by the frame after it, so a change is this late at most.
    constexpr double frame = 0.051;
}

TEST_F(Stage, AClipAddsToThePoseUntilItEnds) {
    send("animation.test.Raise");
    run(2, [&](double t) {
        const auto arm = added("rightarm");
        const float expected = t <= 1 ? float(t) : 0;
        ASSERT_NEAR(arm.rotation.x, -90 * expected, 1e-3f) << t;
        ASSERT_NEAR(arm.position.y, 4 * expected, 1e-3f) << t;
        ASSERT_EQ(posed, t <= 1) << t;
    });
}

TEST_F(Stage, AHeldClipFadesOutTheShortWay) {
    send("animation.test.hold", "", 0.2f);
    double ended = -1;
    glm::mat3 last(1);
    run(1.5, [&](double t) {
        const auto arm = added("rightarm");
        const float scale = added("head").scale.x;
        const float turn = arm.rotation.z;
        if (t < 0.5) {
            ASSERT_NEAR(turn, 400 * t, 1e-2f) << t;
            ASSERT_NEAR(scale, 1 + 2 * t, 1e-3f) << t;
        } else {
            if (ended < 0 && turn != 200) {
                ended = t;
            }
            const double left = ended < 0 ? 1 : std::max(0.0, 1 - (t - ended) / 0.2);
            ASSERT_NEAR(scale, 1 + left, 0.26f) << t;
            const float toRest = std::abs(math::WrapDegrees(turn));
            ASSERT_LE(toRest, 160.1f) << "the arm turns past 180 degrees, not back through 100, " << t;
        }
        ASSERT_FALSE(std::isnan(turn));
        if (t > 0.5 + 0.2 + 2 * frame) {
            ASSERT_NEAR(math::WrapDegrees(turn), 0, 1e-3f) << t;
            ASSERT_FALSE(posed);
        }
    });
    EXPECT_GT(ended, 0);
}

TEST_F(Stage, FadesAreEvenAtEveryFrameRate) {
    send("animation.test.hold", "", 0.2f, "default", "query.state_time >= 0.75");
    run(0.75, [&](double) {
        sample();
    });
    // The first frame at or after 0.75 s starts the fade, which counts from the frame before.
    const double fade = last;
    for (; now < fade + 0.3; now += 1.0 / 240) {
        const float amount = float(std::min(1.0, (now - fade) / 0.2));
        ASSERT_NEAR(added("rightarm").rotation.z, amount < 1 ? 200 + 160 * amount : 0, 0.02f) << now - fade;
        ASSERT_NEAR(added("head").scale.x, 2 - amount, 1e-3f) << now - fade;
    }
}

TEST_F(Stage, ALoopEndsAfterOnePassUnlessTheServerSaysOtherwise) {
    send("animation.test.spin");
    run(1.5, [&](double t) {
        const float turn = added("body").rotation.y;
        if (t < 1) {
            ASSERT_NEAR(turn, 360 * t, 0.02f) << t;
        } else if (t > 1 + 2 * frame) {
            ASSERT_EQ(turn, 0) << t;
        }
    });
    for (const auto& [next, stop] : {std::pair{"default", "0"}, {"default", ""}, {"", "1"}}) {
        requests.clear();
        send("animation.test.spin", "", 0, next, stop);
        const double lead = now - last;
        run(3.3, [&](double t) {
            ASSERT_NEAR(added("body").rotation.y, 360 * std::fmod(t + lead, 1.0), 0.03f)
                << t << " next '" << next << "' stop '" << stop << "'";
        });
    }
}

TEST_F(Stage, ASecondClipReplacesTheFirstOfItsController) {
    send("animation.test.hold", "a", 0.25f);
    send("animation.test.spin", "b", 0, "default", "0");
    run(0.3, [&](double t) {
        ASSERT_NEAR(added("rightarm").rotation.z, 400 * t, 1e-2f) << t;
        ASSERT_NEAR(added("body").rotation.y, 360 * t, 1e-2f) << "controllers add up, " << t;
    });
    send("animation.test.tilt", "a", 0, "default", "0");
    scope.variables.SetNumber(molang::Intern("tilt"), 40);
    // A clip starts with the time of the frame that shows it first.
    const double lead = now - last;
    run(1, [&](double t) {
        const float amount = float(std::min(1.0, (t + lead) / 0.25));
        const float leaving = float(std::min(400 * (0.3 + t), 200.0));
        const auto arm = added("rightarm");
        ASSERT_NEAR(arm.rotation.x, 40 * amount, 1e-3f) << t;
        const float gone = math::WrapDegrees(leaving + math::WrapDegrees(-leaving) * amount);
        ASSERT_NEAR(math::WrapDegrees(arm.rotation.z - gone), 0, 0.02f)
            << "the first clip runs on while it fades, " << t;
        ASSERT_NEAR(added("body").rotation.y, 360 * std::fmod(0.3 + t, 1.0), 0.02f) << t;
    });
}

TEST_F(Stage, TheSameClipAgainStartsOver) {
    send("animation.test.hold", "", 0.25f, "default", "0");
    run(0.4, [&](double) {
        sample();
    });
    requests.clear();
    send("animation.test.hold", "", 0.25f, "default", "0");
    const double lead = now - last;
    run(0.4, [&](double t) {
        ASSERT_NEAR(added("rightarm").rotation.z, 400 * (t + lead), 1e-2f) << t;
    });
}

// Servers start the swing of their packs with a clip that only runs a script.
TEST_F(Stage, AClipThatRanOutBeforeTheActorAppearedDoesNotRun) {
    const auto swings = [&] {
        return scope.variables.Number(molang::Intern("swings"));
    };
    SimClock::EnterVirtual();
    send("animation.test.swing", "swing");
    send("animation.test.spin", "spin", 0, "default", "0");
    SimClock::Advance(1000);
    sample();
    EXPECT_EQ(swings(), 0) << "the swing was over before anyone saw the player";
    EXPECT_TRUE(posed) << "a loop still plays";
    send("animation.test.swing", "swing");
    SimClock::Advance(1000);
    sample();
    EXPECT_EQ(swings(), 1) << "a slow frame loses no swing of a player on screen";
    player.rest();
    requests.clear();
    send("animation.test.swing", "swing");
    SimClock::Advance(1000);
    sample();
    SimClock::ExitVirtual();
    EXPECT_EQ(swings(), 2) << "the first clip of a player who was there already";
}

TEST_F(Stage, UnknownClipsAreIgnored) {
    send("animation.test.missing");
    sample();
    EXPECT_FALSE(posed);
    send("animation.test.spin", "", 0, "default", "0");
    send("animation.test.missing");
    run(0.7, [&](double t) {
        ASSERT_NEAR(added("body").rotation.y, 360 * t, 1e-2f) << t;
    });
}

TEST_F(Stage, TheNextStateIsAClipOfTheActorOrOneThatWasSent) {
    scope.variables.SetNumber(molang::Intern("tilt"), 40);
    send("animation.test.Raise", "a", 0, "tilt");
    run(3, [&](double t) {
        const auto arm = added("rightarm").rotation;
        if (t > 1 + 2 * frame) {
            ASSERT_LT(glm::length(arm - glm::vec3(40, 5, 0)), 1e-4f) << t;
        }
    });
    requests.clear();
    sample();
    EXPECT_FALSE(posed);
    send("animation.test.spin", "a", 0, "default", "0");
    send("animation.test.Raise", "a", 0, "animation.test.spin");
    run(3, [&](double t) {
        const float turn = added("body").rotation.y;
        if (t > 1 + 2 * frame) {
            ASSERT_TRUE(posed) << t;
            ASSERT_NE(turn, 0) << t;
        }
    });
}

TEST_F(Stage, AClipThatReplacesThePoseDoesSoOnlyAtFullStrength) {
    send("animation.test.replace", "", 0.2f, "default", "query.state_time >= 0.5");
    run(0.5, [&](double t) {
        ASSERT_EQ(sample()["rightarm"].rotation, glm::vec3(10, 0, 0)) << t;
    });
    const double fade = last;
    for (; now < fade + 0.3; now += 1.0 / 240) {
        const float left = float(std::max(0.0, 1 - (now - fade) / 0.2));
        ASSERT_NEAR(added("rightarm").rotation.x, 10 * left, 1e-3f) << now - fade;
    }
}

TEST_F(Stage, APausedGameHoldsThePose) {
    send("animation.test.hold", "", 0.2f);
    for (const double at : {0.2, 0.31, 0.6, 0.62, 0.7}) {
        now = 5 + at;
        const auto before = added("rightarm").rotation;
        for (int i = 0; i < 5; ++i) {
            ASSERT_EQ(added("rightarm").rotation, before) << at;
        }
    }
}

TEST(ServerAnimationTracker, AnEmoteAndAClipOnItsControllerReplaceEachOther) {
    EntityTracker tracker;
    tracker.AddPlayer(8, 80, "uuid", "Player", {}, 0, 0, 0, 0, "");
    const std::array<uint64_t, 2> targets{7, 8};
    const auto clip = [](const char* controller) {
        return std::make_shared<const ServerAnimation>(ServerAnimation{"animation.test.hold", controller});
    };
    const auto check = [&](bool emoting, size_t clips) {
        Entity self, other;
        tracker.CopyLocalPresentation(self);
        ASSERT_TRUE(tracker.Find(8, other));
        for (const auto* e : {&self, &other}) {
            EXPECT_EQ(e->emote.id != emotes::Id::None && !e->emote.stopped, emoting);
            EXPECT_EQ(std::ranges::count_if(e->serverAnimations,
                                            [](const auto& request) {
                                                return !request->animation.empty();
                                            }),
                      clips);
            if (emoting && !e->serverAnimations.empty()) {
                EXPECT_TRUE(e->serverAnimations.back()->animation.empty()) << "the emote ends the clip";
            }
        }
    };
    tracker.PlayServerAnimation(targets, 7, clip("__runtime_controller"));
    check(false, 1);
    EXPECT_TRUE(tracker.StartLocalEmote(emotes::Id::Wave));
    EXPECT_TRUE(tracker.StartRemoteEmote(8, emotes::Id::Wave));
    check(true, 1);
    tracker.PlayServerAnimation(targets, 7, clip("controller.test"));
    Entity other;
    ASSERT_TRUE(tracker.Find(8, other));
    EXPECT_FALSE(other.emote.stopped) << "another controller leaves the emote alone";
    tracker.PlayServerAnimation(targets, 7, clip("__runtime_controller"));
    check(false, 2);
}

TEST_F(Stage, AnEndedClipFadesUnderAnEmote) {
    send("animation.test.hold", "__runtime_controller", 0.2f, "default", "0");
    run(1, [&](double) {
        sample();
    });
    requests.push_back(
        std::make_shared<const ServerAnimation>(ServerAnimation{.controller = "__runtime_controller"}));
    const double lead = now - last;
    run(0.4, [&](double t) {
        const float amount = float(std::min(1.0, (t + lead) / 0.2));
        ASSERT_NEAR(added("rightarm").rotation.z, amount < 1 ? 200 + 160 * amount : 0, 0.02f) << t;
    });
    EXPECT_FALSE(posed);
}

// A clip adds to the angles of the joints, so the player's own must be the ones of the pack.
TEST_F(Stage, PlayersMoveLikeThePackInEveryState) {
    const std::string pack = test::vanillaPack();
    if (pack.empty()) {
        GTEST_SKIP() << "set PERLIN_VANILLA_PACK to the extracted vanilla resource pack";
    }
    const test::VanillaPlayer vanilla(pack);
    attachable::AnimationLibrary custom;
    custom.LoadAnimations(R"({"animations": {"animation.test.pose": {"loop": true, "bones": {
        "root": {"rotation": [10, 40, -20], "position": [1, 2, 3]}, "body": {"rotation": [20, -30, 15]},
        "head": {"rotation": [-15, 25, 30]}, "rightarm": {"rotation": [-70, 35, 50], "position": [0, 1, 0]},
        "leftarm": {"rotation": [40, -60, 25]}, "rightleg": {"rotation": [-35, 20, 10]},
        "leftleg": {"rotation": [25, -15, -40]}}}}})");
    const auto& clip = *custom.Find("animation.test.pose");
    const auto local = [](const Pose& pose, const char* bone) {
        const auto found = pose.find(bone);
        const auto x = found == pose.end() ? attachable::BoneXform{} : found->second;
        return glm::translate(glm::mat4(1), x.position) * attachable::EulerZYX(x.rotation);
    };
    e.isPlayer = true;
    host.pitch = 20;
    host.bodyYaw = 30;
    host.headYaw = 55;
    host.limbAmount = 0.6f;
    struct Case {
        uint64_t flags;
        float swim;
        std::string item;
        bool crawling = false;
    };
    for (const auto& state :
         {Case{0, 0, ""}, Case{0, 0, "minecraft:diamond_sword"}, Case{flag::Sneaking, 0, ""},
          Case{flag::Riding, 0, ""}, Case{flag::Gliding, 0, ""}, Case{flag::Swimming, 1, ""},
          Case{flag::Swimming, 0.4f, ""}, Case{0, 1, "", true}}) {
        e.flags = state.flags;
        e.mainHand = state.item;
        e.crawling = state.crawling;
        host.swimAmount = state.swim;
        for (float phase = 0; phase < 20; phase += 0.37f) {
            // Without a history the pack's strokes stand at their first frame.
            host.limbSwing = state.swim > 0 ? 0 : phase;
            host.life = phase;
            for (const float attack : {0.0f, 0.3f, 0.8f}) {
                auto own = entity::bedrock::PlayerPose(host, attack, false);
                auto expected = vanilla.pose(host, {{"attack_time", attack}});
                attachable::Apply(clip, scope, 0, 1, own);
                attachable::Apply(clip, scope, 0, 1, expected);
                for (const char* bone :
                     {"root", "body", "head", "leftarm", "rightarm", "leftleg", "rightleg"}) {
                    const auto a = local(own, bone), b = local(expected, bone);
                    for (int column = 0; column < 4; ++column) {
                        ASSERT_LT(glm::length(a[column] - b[column]), 0.004f)
                            << bone << " flags " << state.flags << " swim " << state.swim << " phase "
                            << phase << " attack " << attack;
                    }
                }
            }
        }
    }
}
