#include "client/systems/player/component/bedrock/UpcomingUpdates.hpp"
#include "client/systems/player/correction/MovementFlagCorrection.hpp"
#include "client/systems/player/correction/PositionCorrection.hpp"
#include "client/systems/player/correction/Replay.hpp"
#include "client/systems/player/component/bedrock/MovingPlayer.hpp"
#include "client/systems/player/component/bedrock/Simulated.hpp"

#include <gtest/gtest.h>
#include <cmath>

using namespace perlin;
using namespace perlin::movement;

namespace {

    struct Air final : physics::World {
        physics::BlockShape Query(int, int, int) const override {
            return {};
        }
    };

    // A player who falls through the ticks 1 to 10.
    struct Fall {
        Air air;
        PredictedTicks history;
        UpcomingUpdates upcoming;
        physics::State state;

        Fall() {
            entt::registry actors;
            const entt::entity player = spawn(actors, MovingPlayer{});
            actors.emplace<Simulated>(player);
            actors.get<physics::State>(player).y = 100;
            const Body start(actors, player);
            for (uint64_t tick = 1; tick <= 10; ++tick) {
                PredictedTick next{.tick = tick, .orders = Orders(actors, player)};
                next.before = tick == 1 ? start : history.ticks.back().after;
                history.record(std::move(next));
                replay(history, tick - 1, history.ticks.back().before, air);
            }
            state = history.ticks.back().after.get<physics::State>();
        }
        size_t end() const {
            return history.ticks.size();
        }
        physics::State replayFrom(size_t first) {
            return replay(history, first, history.ticks[first].before, air).get<physics::State>();
        }
    };

    session::ServerMotion teleport(uint64_t tick, double x) {
        session::ServerMotion out{.poseChanged = true, .teleport = true, .filterTravel = true, .tick = tick};
        out.pos[0] = x;
        out.pos[1] = 100;
        return out;
    }

    TEST(PredictionCorrection, ReplayWithoutChangesEndsAtTheSamePlace) {
        Fall fall;
        const auto landed = fall.replayFrom(3);
        EXPECT_EQ(landed.y, fall.state.y) << "replaying unchanged ticks ends at the same place";
        EXPECT_EQ(landed.vy, fall.state.vy);
    }

    TEST(PredictionCorrection, ReplayFeelsTheWaterAgain) {
        struct Lake final : physics::World {
            physics::BlockShape Query(int, int y, int) const override {
                physics::BlockShape shape;
                if (y < 65) {
                    shape.isAir = false;
                    shape.fluid = 1;
                    shape.fluidDepth = 0;
                    shape.fluidLevel = 8.0f / 9.0f;
                }
                return shape;
            }
        } lake;
        entt::registry actors;
        const entt::entity player = spawn(actors, MovingPlayer{});
        actors.emplace<Simulated>(player);
        actors.emplace<Swimming>(player);
        actors.get<JumpInput>(player).held = true;
        actors.get<SwimAmount>(player).value = 1;
        for (int i = 0; i < 30; ++i) {
            actors.get<EyeLevel>(player).Tick(1.22f, true);
        }
        auto& state = actors.get<physics::State>(player);
        state.swimming = true;
        state.collisionHeight = static_cast<float>(physics::kCrawlHeight);
        state.y = 60;
        PredictedTicks history;
        history.record({.tick = 1, .orders = Orders(actors, player)});
        EXPECT_GT(replay(history, 0, Body(actors, player), lake).get<physics::State>().vy, 0)
            << "the jump key lifts a swimmer whose head is under water";
        state.y = 64.6;
        EXPECT_EQ(replay(history, 0, Body(actors, player), lake).get<physics::State>().vy, 0)
            << "a correction to the surface holds them there";
    }

    TEST(PredictionCorrection, VelocityPushesFromTheTickAfterItsStamp) {
        Fall fall;
        const auto first = correctMotion(fall.history, fall.upcoming, 40, {5, {1, 0, 0}});
        EXPECT_EQ(first, 5) << "a velocity pushes from the tick after its stamp";
        EXPECT_GT(fall.replayFrom(first).x, 1);
        EXPECT_EQ(correctMotion(fall.history, fall.upcoming, 40, {10, {1, 0, 0}}), fall.end())
            << "a velocity for the newest tick waits";
        EXPECT_TRUE(fall.upcoming.takeMotion().has_value())
            << "the next tick takes the waiting velocity once";
        EXPECT_FALSE(fall.upcoming.takeMotion());
    }

    TEST(PredictionCorrection, TeleportMovesTheTicksAfterIt) {
        Fall fall;
        fall.upcoming.motion.push_back({4, {1, 0, 0}});
        const auto first = insertTeleport(fall.history, fall.upcoming, teleport(5, 8));
        EXPECT_EQ(first, 5) << "the ticks after a teleport start from its place";
        EXPECT_EQ(fall.replayFrom(first).x, 8);
        EXPECT_TRUE(fall.upcoming.motion.empty()) << "a teleport drops the velocity from before it";
        EXPECT_EQ(correctMotion(fall.history, fall.upcoming, 40, {5, {1, 0, 0}}), fall.end())
            << "a velocity from before the teleport is ignored";
        EXPECT_TRUE(fall.upcoming.motion.empty());

        insertTeleport(fall.history, fall.upcoming, teleport(10, 20));
        EXPECT_FALSE(fall.upcoming.takeTeleport(10)) << "a teleport waits for the tick after its stamp";
        const auto due = fall.upcoming.takeTeleport(11);
        ASSERT_TRUE(due) << "the tick after the stamp takes the teleport";
        EXPECT_EQ(due->pos[0], 20);
        EXPECT_FALSE(fall.upcoming.takeTeleport(12)) << "a teleport is taken once";
    }

    TEST(PredictionCorrection, MissingStampsLeaveTheRetainedWindowIntact) {
        struct Sample {
            uint64_t tick;
        };
        TickHistory<Sample> history;
        for (uint64_t tick = 1; tick <= 1000000; ++tick)
            history.record({tick * 2});
        ASSERT_EQ(history.ticks.size(), 200u);
        EXPECT_EQ(history.rewind(1999999), nullptr);
        EXPECT_EQ(history.rewind(2000001), nullptr);
        ASSERT_EQ(history.ticks.size(), 200u);
        EXPECT_EQ(history.ticks.front().tick, 1999602u);
        ASSERT_NE(history.rewind(1999998), nullptr);
        EXPECT_EQ(history.ticks.size(), 2u);
        EXPECT_FALSE(expiredPrediction(UINT64_MAX - 1, UINT64_MAX, 40));
        EXPECT_TRUE(expiredPrediction(100, 300, 1000));
    }

    TEST(PredictionCorrection, CorrectionForgetsOlderTicks) {
        Fall fall;
        session::ServerMotion server{.correction = true, .tick = 4};
        auto* predicted = fall.history.rewind(4);
        ASSERT_TRUE(predicted) << "a correction forgets the ticks before it";
        EXPECT_EQ(fall.end(), 7);
        place(predicted->after.edit<physics::State>(), server);
        EXPECT_TRUE(agrees(predicted->after.get<physics::State>(), server))
            << "a corrected tick agrees with the server";
        server.pos[2] += 0.01;
        EXPECT_FALSE(agrees(predicted->after.get<physics::State>(), server))
            << "a centimetre is a disagreement";
        server.pos[2] -= 0.01;
        server.onGround = true;
        EXPECT_FALSE(agrees(predicted->after.get<physics::State>(), server))
            << "standing on the ground must agree as well";
        EXPECT_FALSE(fall.history.rewind(2)) << "a correction for a forgotten tick finds nothing";
    }

    TEST(PredictionCorrection, FlagsCoverTheTicksSince) {
        Fall fall;
        const auto start = correctMovementFlags(
            fall.history, 40, {.tick = 6, .gliding = true, .sprinting = false}, {}, fall.state);
        EXPECT_EQ(start.gliding, true) << "a glide that the server started covers the ticks since";
        EXPECT_FALSE(start.sprinting);
        EXPECT_EQ(start.firstReplayed, 6);
        EXPECT_FALSE(fall.history.ticks[5].orders.has<Gliding>()) << "the stamped tick stays as it was";
        EXPECT_TRUE(fall.history.ticks[6].orders.has<Gliding>());

        const auto stop = correctMovementFlags(fall.history, 40, {.tick = 6}, {.gliding = true}, fall.state);
        EXPECT_FALSE(stop.gliding) << "flags that agree with their tick change nothing";
        EXPECT_EQ(stop.firstReplayed, fall.end());

        const auto now =
            correctMovementFlags(fall.history, 0, {.sprinting = true}, {.gliding = true}, fall.state);
        EXPECT_EQ(now.sprinting, true) << "without a rewind window the flags apply now";
        EXPECT_EQ(now.gliding, false);
        EXPECT_EQ(now.firstReplayed, fall.end());
    }

    TEST(PredictionCorrection, ServerEndsTheSwim) {
        Fall fall;
        for (size_t i = 4; i < fall.end(); ++i) {
            fall.history.ticks[i].orders.set<Swimming>(true);
        }
        const auto now = correctMovementFlags(fall.history, 40, {}, {.swimming = true}, fall.state);
        EXPECT_EQ(now.swimming, false) << "flags without a tick count now";
        EXPECT_EQ(now.firstReplayed, fall.end());

        const auto stop = correctMovementFlags(fall.history, 40, {.tick = 7}, {.swimming = true}, fall.state);
        EXPECT_EQ(stop.swimming, false);
        EXPECT_EQ(stop.firstReplayed, 7);
        EXPECT_TRUE(fall.history.ticks[6].orders.has<Swimming>()) << "the stamped tick stays as it was";
        EXPECT_FALSE(fall.history.ticks[7].orders.has<Swimming>());

        const auto unknown = correctMovementFlags(fall.history, 40, {}, {.crawling = true}, fall.state);
        EXPECT_FALSE(unknown.crawling) << "a server that does not mention crawling does not end it";
    }

    TEST(PredictionCorrection, GivenSizeCoversTheTicksSince) {
        Fall fall;
        const auto same = correctBodySize(fall.history, 40, {.tick = 6});
        EXPECT_FALSE(same.applies) << "the size that the tick had changes nothing";
        EXPECT_EQ(same.firstReplayed, fall.end());

        EXPECT_TRUE(correctBodySize(fall.history, 40, {.height = 0.6f}).applies);
        const auto low = correctBodySize(fall.history, 40, {.tick = 6, .height = 0.6f});
        EXPECT_TRUE(low.applies);
        EXPECT_EQ(low.firstReplayed, 6);
        fall.replayFrom(6);
        EXPECT_EQ(fall.history.ticks[5].after.get<physics::State>().collisionHeight, 1.8f);
        EXPECT_EQ(fall.history.ticks[9].after.get<physics::State>().collisionHeight, 0.6f);

        Fall crouching;
        for (size_t i = 8; i < crouching.end(); ++i) {
            crouching.history.ticks[i].orders.set<ForcedSneak>(true);
        }
        const auto ended = correctBodySize(crouching.history, 40, {.tick = 6, .height = 0.6f});
        EXPECT_FALSE(ended.applies) << "our own pose gives the body its size again";
        EXPECT_TRUE(crouching.history.ticks[7].orders.has<GivenSize>());
        EXPECT_FALSE(crouching.history.ticks[8].orders.has<GivenSize>());
    }

    TEST(PredictionCorrection, GlidingTicksDoNotSwim) {
        Fall fall;
        fall.history.ticks[6].orders.set<Swimming>(true);
        correctMovementFlags(fall.history, 40, {.tick = 6, .gliding = true, .sprinting = false}, {},
                             fall.state);
        EXPECT_TRUE(fall.history.ticks[6].orders.has<Gliding>());
        EXPECT_FALSE(fall.history.ticks[6].orders.has<Swimming>());
        fall.history.ticks[7].orders.set<Swimming>(true);
        correctMovementFlags(fall.history, 40, {.tick = 7}, {.gliding = true}, fall.state);
        EXPECT_FALSE(fall.history.ticks[7].orders.has<Gliding>()) << "a tick that stops gliding falls";
        EXPECT_FALSE(fall.history.ticks[7].orders.has<Swimming>());
    }

    TEST(PredictionCorrection, FreezeThawsThroughTheTicksSince) {
        Fall fall;
        EXPECT_EQ(correctFreeze(fall.history, {.tick = 10, .strength = 0.5f}, 0.5f), 0.5f)
            << "a confirmed freeze stays";
        EXPECT_EQ(correctFreeze(fall.history, {.tick = 40, .strength = 0.5f}, 0.1f), 0.1f)
            << "a freeze for an unknown tick is ignored";
        EXPECT_LT(correctFreeze(fall.history, {.tick = 8, .strength = 0.5f}, 0.1f), 0.5f)
            << "a wrong freeze thaws through the ticks since";
    }
}
