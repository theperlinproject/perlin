#include "client/systems/actor/EntityTracker.hpp"

#include "network/java/JavaVersions.hpp"
#include "world/movement/PlayerPhysics.hpp"
#include <gtest/gtest.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace perlin::entity;

namespace {

    Entity Get(const EntityTracker& t, uint64_t rid) {
        Entity e;
        t.Find(rid, e);
        return e;
    }
}

TEST(ActorLerp, InterpolatesOnlyShortMoves) {
    Entity e;
    e.prevPos = {0, 3, 0};
    e.pos = {2, 3, 0};
    EXPECT_EQ(e.InterpolatedPosition(0.5), glm::dvec3(1, 3, 0));
    e.pos = {20, 5, 0};
    EXPECT_EQ(e.InterpolatedPosition(0.5), e.pos);
}

TEST(ActorLerp, ServerCanRemoveTheBox) {
    EntityTracker t;
    t.AddPlayer(1, 101, "player", "Player", {0, 64, 0}, 0, 0, 0, 0, "");
    t.SetBoundingBox(1, -1.0f, 0.6f);
    EXPECT_FALSE(Get(t, 1).NoBox());
    EXPECT_EQ(Get(t, 1).boxHeight, 0.6f);
    t.SetBoundingBox(1, 0.0f, -1.0f);
    EXPECT_TRUE(Get(t, 1).NoBox());
    t.SetBoundingBox(1, 0.6f, -1.0f);
    EXPECT_FALSE(Get(t, 1).NoBox());
    EXPECT_EQ(Get(t, 1).boxHeight, 0.6f);
}

TEST(ActorLerp, ServerAnimationsAreQueuedPerActor) {
    EntityTracker t;
    t.AddEntity(1, 101, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.AddEntity(2, 102, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    const uint64_t targets[] = {1, 3, 99, 1};
    const auto first = std::make_shared<const ServerAnimation>(
        ServerAnimation{"animation.test.first", "test", {}, {}, 0.25f});
    t.PlayServerAnimation(targets, 3, first);
    EXPECT_EQ(Get(t, 1).serverAnimations, ServerAnimations{first});
    EXPECT_TRUE(Get(t, 2).serverAnimations.empty());
    EXPECT_EQ(t.LocalServerAnimations(), ServerAnimations{first});
    EXPECT_EQ(t.Count(), 2);

    const auto second = std::make_shared<const ServerAnimation>(
        ServerAnimation{"animation.test.second", "test", "animation.test.first", {}, 0.5f});
    t.PlayServerAnimation(targets, 3, second);
    EXPECT_EQ(Get(t, 1).serverAnimations, (ServerAnimations{first, second}));
    const auto repeated = std::make_shared<const ServerAnimation>(*first);
    t.PlayServerAnimation(targets, 3, repeated);
    EXPECT_EQ(Get(t, 1).serverAnimations, (ServerAnimations{second, repeated}));
    t.Remove(101);
    t.AddEntity(1, 105, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    EXPECT_TRUE(Get(t, 1).serverAnimations.empty());
    t.Clear();
    EXPECT_TRUE(t.LocalServerAnimations().empty());
}

TEST(ActorLerp, MovesInThreeSteps) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.TickInterpolation();

    t.Move(1, {3, 0, 0}, 0, 90, 90, true, Kind::Lerp);
    EXPECT_NEAR(Get(t, 1).pos.x, 0, 1e-9);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 1, 1e-9);
    EXPECT_NEAR(Get(t, 1).prevPos.x, 0, 1e-9);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 2, 1e-9);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 3, 1e-9);
    EXPECT_NEAR(Get(t, 1).yaw, 90.0f, 1e-4f);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 3, 1e-9);
    EXPECT_NEAR(Get(t, 1).prevPos.x, 3, 1e-9);
}

TEST(ActorLerp, LastTargetWins) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.TickInterpolation();
    t.Move(1, {3, 0, 0}, 0, 0, 0, true, Kind::Lerp);
    t.TickInterpolation();
    t.Move(1, {7, 0, 0}, 0, 0, 0, true, Kind::Lerp);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 3, 1e-9);
}

TEST(ActorLerp, DeltaKeepsMissingAxes) {
    EntityTracker t;
    t.AddEntity(1, 1, "minecraft:zombie", {0, 5, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.TickInterpolation();
    const double x = 4;
    t.MoveDelta(1, &x, nullptr, nullptr, nullptr, nullptr, nullptr, true, false, 4);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 1, 1e-9);
    EXPECT_NEAR(Get(t, 1).pos.y, 5, 1e-9);
}

TEST(ActorLerp, OrderedDeltasQueue) {
    EntityTracker t;
    t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.TickInterpolation();
    const double a = 3, b = 9;
    t.MoveDelta(1, &a, nullptr, nullptr, nullptr, nullptr, nullptr, true, false, 0, true);
    t.MoveDelta(1, &b, nullptr, nullptr, nullptr, nullptr, nullptr, true, false, 0, false);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 1, 1e-9);
    t.TickInterpolation();
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 3, 1e-9);

    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 9, 1e-9);
}

TEST(ActorLerp, TeleportsSnapUnlessTiny) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.TickInterpolation();
    t.Move(1, {10, 0, 0}, 0, 0, 0, true, Kind::Teleport);
    EXPECT_NEAR(Get(t, 1).pos.x, 10, 1e-9);
    t.Move(1, {10.3, 0, 0}, 0, 0, 0, true, Kind::Teleport);
    EXPECT_NEAR(Get(t, 1).pos.x, 10, 1e-9);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 1).pos.x, 10.1, 1e-9);
}

TEST(ActorLerp, SmallTeleportLerps) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.Move(1, {2, 0, 0}, 0, 0, 0, true, Kind::Lerp);
    EXPECT_NEAR(Get(t, 1).pos.x, 2, 1e-9);
}

TEST(ActorLerp, HeadTurnsDoNotMoveTheBody) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    for (uint64_t id : {1, 2})
        t.AddPlayer(id, static_cast<int64_t>(id), "", "", {0, 0, 0}, 0, 0, 0, 0, "");
    t.TickInterpolation();
    for (uint64_t id : {1, 2})
        t.Move(id, {12, 1.62, 3}, 0, 90, 90, true, Kind::Lerp, 6, true);
    t.TickInterpolation();
    for (uint64_t id : {1, 2})
        t.Move(id, {24, 1.62, 6}, 0, 120, 120, true, Kind::Lerp, 4);
    const Entity before = Get(t, 1);
    t.RotateHead(1, 10, 135, false);
    const Entity head = Get(t, 1);
    EXPECT_EQ(head.pos, before.pos);
    EXPECT_EQ(head.prevPos, before.prevPos);
    EXPECT_EQ(head.yaw, before.yaw);
    EXPECT_EQ(head.headYaw, before.headYaw) << "the head turns there in three ticks";
    EXPECT_FALSE(head.onGround);
    float turned = before.headYaw;
    for (int tick = 0; tick < 9; ++tick) {
        t.TickInterpolation();
        const Entity rotated = Get(t, 1), control = Get(t, 2);
        EXPECT_EQ(rotated.pos, control.pos);
        EXPECT_EQ(rotated.yaw, control.yaw);
        EXPECT_GE(rotated.headYaw, turned);
        turned = rotated.headYaw;
        if (tick >= 2) {
            EXPECT_EQ(rotated.pitch, 10);
            EXPECT_EQ(rotated.headYaw, 135);
        }
    }
}

TEST(ActorLerp, ArrowsFollowTheirPath) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.AddEntity(2, 2, "minecraft:arrow", {0, 10, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(2, {1.0, 0.0, 0.0}, false);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 2).pos.x, 1, 1e-9);
    t.TickInterpolation();
    EXPECT_EQ(Get(t, 2).pos.x, 1.99f);
    EXPECT_EQ(Get(t, 2).pos.y, 9.95f);
    t.Move(2, {2.1, 9.9, 0}, 0, 0, 0, true, Kind::Lerp);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 2).pos.x, 2.1, 1e-9);
    EXPECT_NEAR(Get(t, 2).pos.y, 9.9, 1e-9);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 2).pos.x, 2.1, 1e-9);
}

TEST(ActorLerp, JavaArrowSlowsInWaterAndKeepsAirDragInLava) {
    for (const char* type : {"minecraft:arrow", "minecraft:spectral_arrow"}) {
        for (const uint8_t fluid : {1, 2}) {
            EntityTracker t;
            t.UseJavaSystems(perlin::java::Version::Release1201);
            t.SetPredictionTerrain({{}, [fluid](int, int, int) {
                                        perlin::physics::BlockShape shape;
                                        shape.fluid = fluid;
                                        return shape;
                                    }});
            t.AddEntity(2, 2, type, {0, 10, 0}, 0, 0, 0, 0, 1, 0, 0, 0, true);
            t.SetMotion(2, {1, 0, 0});
            t.TickInterpolation();
            t.TickInterpolation();
            EXPECT_NEAR(Get(t, 2).pos.x, fluid == 1 ? 1.6 : 1.99, 1e-7);
            EXPECT_NEAR(Get(t, 2).pos.y, 9.95, 1e-7);
        }
    }
}

TEST(ActorLerp, ItemsFollowTheirPath) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.AddItem(3, 3, {0, 5, 0}, "minecraft:stone", 1, 0, 0, false);
    t.SetMotion(3, {0, 0, 0});
    t.TickInterpolation();
    t.Move(3, {0.5, 5, 0}, 0, 0, 0, false, Kind::Lerp);
    EXPECT_NEAR(Get(t, 3).pos.x, 0, 1e-9);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 3).pos.x, 0.5, 1e-9);
    EXPECT_NEAR(Get(t, 3).prevPos.x, 0, 1e-9);
}

TEST(ActorLerp, ItemsKeepTheirHeightWhenTheyAreMoved) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.AddItem(3, 3, {0, 5, 0}, "minecraft:stone", 1, 0, 0, false);
    t.SetMotion(3, {0, 0, 0});
    t.Move(3, {0.5, 5.125, 0}, 0, 0, 0, true, Kind::Lerp);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 3).pos.y, 5, 1e-9);
    const double y = 6.125;
    t.MoveDelta(3, nullptr, &y, nullptr, nullptr, nullptr, nullptr, true, false, 1, false);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 3).pos.y, 6, 1e-9);
}

TEST(ActorLerp, SnapshotsMoveCollectedItems) {
    EntityTracker t;
    t.AddEntity(1, 1, "minecraft:zombie", {4, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.AddItem(5, 50, {0, 0, 0}, "minecraft:stone", 1, 0, 0, false);
    t.Pickup(5, 1);
    t.Remove(50);
    Entity flying;
    EXPECT_TRUE(t.Find(5, flying));
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    std::vector<Entity> seen;
    t.Snapshot(seen);
    for (const Entity& e : seen)
        if (e.runtimeId == 5) {
            EXPECT_GT(e.pos.x, 0.0);
            EXPECT_LT(e.pos.x, 4.0);
            EXPECT_GT(e.scale, 0.0f);
            EXPECT_LT(e.scale, 1.0f);
        }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    t.Snapshot(seen);
    EXPECT_FALSE(t.Find(5, flying));
    EXPECT_TRUE(t.Find(1, flying));
}

TEST(ActorLerp, ReusedIdsKeepTheirItem) {
    EntityTracker t;
    t.AddItem(6, 60, {0, 0, 0}, "minecraft:stone", 1, 0, 0, false);
    t.Pickup(6, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    std::vector<Entity> seen;
    t.Snapshot(seen);
    t.AddItem(6, 61, {2, 0, 0}, "minecraft:dirt", 1, 0, 0, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    t.Snapshot(seen);
    Entity reused;
    EXPECT_TRUE(t.Find(6, reused));
    EXPECT_EQ(reused.scale, 1.0f);
    EXPECT_NEAR(reused.pos.x, 2, 1e-9);
}

TEST(ActorLerp, FallingItemsFollowTheServer) {
    using Kind = EntityTracker::MoveKind;
    // A falling block between the server's corrections (sent every 5 ticks) keeps falling on the
    // client along the same path as the server's tick, so it moves every tick.
    EntityTracker t;
    t.SetItemCollider([](double, double y0, double, double, double, double) {
        return y0 < 0.0;
    });
    t.AddEntity(9, 9, "minecraft:falling_block", {0.5, 20, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
    double y = 20, vy = 0, last = Get(t, 9).pos.y;
    for (int tick = 1; tick <= 40; tick++) {
        vy = (vy - 0.04) * 0.98;
        y = std::max(0.0, y + vy);
        t.TickInterpolation();
        if (tick % 5 == 0)
            t.Move(9, {0.5, y, 0.5}, 0, 0, 0, false, Kind::Lerp);
        const double now = Get(t, 9).pos.y;
        if (y > 0.0) {
            EXPECT_LT(now, last) << "tick " << tick;
        }
        EXPECT_NEAR(now, y, 1e-3) << "tick " << tick;
        last = now;
    }
    EXPECT_GE(Get(t, 9).pos.y, 0.0);
    // A late correction is eased in, not jumped to.
    t.Move(9, {0.5, Get(t, 9).pos.y + 0.5, 0.5}, 0, 0, 0, false, Kind::Lerp);
    const double before = Get(t, 9).pos.y;
    t.TickInterpolation();
    EXPECT_LT(Get(t, 9).pos.y - before, 0.4);
}

TEST(ActorLerp, TextsOfServersStayInTheAir) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.SetItemCollider([](double, double y0, double, double, double, double) {
        return y0 < 0.0;
    });
    t.AddEntity(9, 9, "minecraft:falling_block", {0.5, 20, 0.5}, 0, 0, 0, flag::Immobile, 1, 0, 0, 0);
    for (int tick = 0; tick < 40; ++tick)
        t.TickInterpolation();
    EXPECT_EQ(Get(t, 9).pos.y, 20.0);
    t.Move(9, {0.5, 21, 0.5}, 0, 0, 0, false, Kind::Lerp);
    for (int tick = 0; tick < 20; ++tick)
        t.TickInterpolation();
    EXPECT_NEAR(Get(t, 9).pos.y, 21.0, 1e-3) << "the server can still move it";
}

TEST(ActorLerp, ArrowsPredictBetweenUpdates) {
    // Real tracker regressions: sparse motion updates, ground anchor, and impacts.
    EntityTracker t;
    t.SetItemCollider([](double x0, double y0, double, double x1, double, double) {
        return y0 < 0 || (x0 < 5.125 && x1 > 5.0);
    });
    t.AddEntity(10, 10, "minecraft:arrow", {0, 3, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(10, {0.7, 0.2, 0});
    for (int i = 0; i < 6; ++i)
        t.TickInterpolation();
    EXPECT_GT(Get(t, 10).pos.x, 4.0);
    double before = Get(t, 10).pos.x;
    float yaw = 50;
    t.MoveDelta(10, nullptr, nullptr, nullptr, nullptr, &yaw, nullptr, false);
    t.TickInterpolation();
    EXPECT_GT(Get(t, 10).pos.x, before);
    for (int i = 0; i < 6; ++i)
        t.TickInterpolation();
    EXPECT_LT(Get(t, 10).pos.x, 5.0);
    EXPECT_GT(Get(t, 10).pos.x, 4.99);
    t.ArrowShake(10);
    const auto impacted = Get(t, 10).pos;
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 10).pos.x, impacted.x, 1e-9);
    t.SetMotion(10, {-1, 0.1, 0}, false);
    t.TickInterpolation();
    EXPECT_LT(Get(t, 10).pos.x, impacted.x - .9);
}

TEST(ActorLerp, TntFuseCountsDown) {
    EntityTracker t;
    t.SetItemCollider([](double, double y0, double, double, double, double) {
        return y0 < 0.5;
    });
    t.AddEntity(11, 11, "minecraft:tnt", {0, 0.4, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(11, {0, -0.2, 0});
    t.SetFuseLength(11, 12);
    for (int i = 0; i < 10; ++i) {
        t.TickInterpolation();
        EXPECT_GE(Get(t, 11).pos.y, 0.5);
        EXPECT_LT(Get(t, 11).pos.y, 0.5001);
    }
    EXPECT_EQ(Get(t, 11).fuseTicks, 2);
}

TEST(ActorLerp, TntStaysAboveTheGround) {
    using Kind = EntityTracker::MoveKind;
    // Grounded updates cannot push primed TNT into a support between ticks.
    EntityTracker t;
    t.SetItemCollider([](double, double y0, double, double, double, double) {
        return y0 < 1.0;
    });
    t.AddEntity(12, 12, "minecraft:tnt", {0.5, 3.0, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(12, {0, -4.0, 0});
    t.TickInterpolation();
    EXPECT_GE(Get(t, 12).pos.y, 1.0);
    EXPECT_LT(Get(t, 12).pos.y, 1.001);
    for (int i = 0; i < 8; ++i) {
        t.Move(12, {0.5, 0.1, 0.5}, 0, 0, 0, true, Kind::Lerp);
        EXPECT_GE(Get(t, 12).pos.y, 1.0);
        EXPECT_GE(Get(t, 12).prevPos.y, 1.0);
        t.SetMotion(12, {0, -0.1, 0});
        t.TickInterpolation();
        EXPECT_GE(Get(t, 12).pos.y, 1.0);
        EXPECT_LT(Get(t, 12).pos.y, 1.001);
    }
    t.SetMotion(12, {0, 0.5, 0}, false);
    t.TickInterpolation();
    EXPECT_GT(Get(t, 12).pos.y, 1.4);
}

TEST(ActorLerp, ServerDrivenTntDoesNotFall) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.AddEntity(13, 13, "minecraft:tnt", {0.5, 4.0, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(13, {0, -1, 0});
    for (int i = 0; i < 10; ++i)
        t.TickInterpolation();
    EXPECT_NEAR(Get(t, 13).pos.y, 4.0, 1e-9);
    t.Move(13, {0.5, 3.0, 0.5}, 0, 0, 0, true, Kind::Lerp);
    t.TickInterpolation();
    EXPECT_NEAR(Get(t, 13).pos.y, 3.0, 1e-9);
}

TEST(ActorLerp, FallingBlocksWaitForTheirSupport) {
    // Streaming columns exist before their support section arrives. An installed
    // collider alone cannot distinguish the missing section from empty space.
    for (const char* type : {"minecraft:tnt", "minecraft:falling_block"}) {
        EntityTracker t;
        bool ready = false;
        t.SetPredictionTerrain({[&](int cx, int cz) {
                                    return ready && cx == -1 && cz == 0;
                                },
                                {}});
        t.SetItemCollider([&](double, double y0, double, double, double y1, double) {
            return ready && y0 < 1.0 && y1 > 0.0;
        });
        t.AddEntity(14, 14, type, {-0.5, 1, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(14, {0, 0, 0});
        for (int i = 0; i < 10; ++i)
            t.TickInterpolation();
        EXPECT_GE(Get(t, 14).pos.y, 1.0);
        ready = true;
        t.TickInterpolation();
        EXPECT_GE(Get(t, 14).InterpolatedPosition(0.5).y, 1.0);
    }
}

TEST(ActorLerp, ContactAtAStepUsesItsOwnColumn) {
    using Kind = EntityTracker::MoveKind;
    // A real server contact at the bottom of a step must use its own X/Z.
    EntityTracker t;
    t.SetItemCollider([](double x0, double y0, double, double, double, double) {
        return y0 < 0 || (x0 < 1 && y0 < 1);
    });
    t.AddEntity(15, 15, "minecraft:tnt", {0.5, 1, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.TickInterpolation();
    t.Move(15, {1.5, 0, 0.5}, 0, 0, 0, true, Kind::Lerp);
    for (int i = 0; i < 8; ++i)
        t.TickInterpolation();
    EXPECT_NEAR(Get(t, 15).pos.y, 0.0, 1e-9);
}

TEST(ActorLerp, ArrowsLaunchFromRest) {
    using Kind = EntityTracker::MoveKind;
    // A resting spawn can be followed by a position-only launch.
    EntityTracker t;
    t.AddEntity(16, 16, "minecraft:arrow", {0, 2, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(16, {});
    t.TickInterpolation();
    t.Move(16, {3, 2, 0}, 0, 0, 0, false, Kind::Lerp);
    t.TickInterpolation();
    EXPECT_GT(Get(t, 16).pos.x, 5.9);
}

TEST(ActorLerp, ArrowsStartWhereTheyAreFired) {
    using Kind = EntityTracker::MoveKind;
    // Servers send the place after the first tick together with the spawn.
    for (const glm::dvec3 vel : {glm::dvec3(3, -1.1, 0), glm::dvec3(1, 0.2, 0)}) {
        const glm::dvec3 eyes(0, 65.62, 0);
        EntityTracker t;
        t.AddEntity(16, 16, "minecraft:arrow", eyes, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(16, vel);
        t.Move(16, eyes + vel, 0, 0, 0, false, Kind::Lerp);
        t.SetMotion(16, vel * 0.99 - glm::dvec3(0, 0.05, 0));
        EXPECT_EQ(Get(t, 16).pos, eyes);
        t.TickInterpolation();
        EXPECT_EQ(Get(t, 16).prevPos, eyes);
        EXPECT_LT(glm::distance(Get(t, 16).pos, eyes + vel), 0.4);
    }
}

TEST(ActorLerp, ServerSamplesReleaseBlockedArrows) {
    using Kind = EntityTracker::MoveKind;
    // A block contact is provisional. A server sample across the wall must
    // release the prediction, even when the discrepancy is less than two blocks.
    EntityTracker t;
    bool ready = false;
    t.SetPredictionTerrain({[&](int cx, int) {
                                return cx < 0 || ready;
                            },
                            [](int x, int y, int z) {
                                perlin::physics::BlockShape shape;
                                if (x == 0 && y == 0 && z == 0)
                                    shape.boxes.push_back({0.01, 0, 0, 0.02, 1, 1});
                                return shape;
                            }});
    t.AddEntity(17, 17, "minecraft:snowball", {-1, 0.5, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(17, {1.5, 0, 0});
    t.TickInterpolation();
    EXPECT_FALSE(Get(t, 17).projBlocked);
    EXPECT_NEAR(Get(t, 17).pos.x, -1, 1e-9);
    ready = true;
    t.TickInterpolation();
    EXPECT_TRUE(Get(t, 17).projBlocked);
    EXPECT_NEAR(Get(t, 17).pos.x, 0.01, 1e-9);
    t.Move(17, {0.5, 0.5, 0.5}, 0, 0, 0, false, Kind::Lerp);
    t.TickInterpolation();
    EXPECT_FALSE(Get(t, 17).projBlocked);
    EXPECT_GT(Get(t, 17).pos.x, 1.9);
}

TEST(ActorLerp, ArrowsTurnOnlyInFlight) {
    using Kind = EntityTracker::MoveKind;
    EntityTracker t;
    t.AddEntity(18, 18, "minecraft:arrow", {0, 4, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(18, {1, 0, 0});
    t.TickInterpolation();
    const auto first = Get(t, 18);
    EXPECT_TRUE(first.flightKnown);
    EXPECT_EQ(first.flightAngles.y, 0);
    EXPECT_EQ(first.vel.y, -0.05f);
    t.TickInterpolation();
    const auto second = Get(t, 18);
    EXPECT_EQ(second.prevFlightAngles.y, 0);
    EXPECT_NEAR(second.flightAngles.y, 0.57825f, 0.001f);
    t.Move(18, {2.5, 4, 0}, 0, 0, 0, false, Kind::Lerp);
    t.ArrowShake(18);
    const auto impact = Get(t, 18);
    t.TickInterpolation();
    EXPECT_EQ(Get(t, 18).pos, impact.pos);
    EXPECT_EQ(Get(t, 18).flightAngles, impact.flightAngles);
    t.Move(18, {2.6, 4, 0}, 0, 0, 0, false, Kind::Lerp);
    t.TickInterpolation();
    EXPECT_EQ(Get(t, 18).vel, glm::dvec3(0));
    EXPECT_EQ(Get(t, 18).pos.x, 2.6);
    t.SetMotion(18, {1, 0, 0}, false);
    t.TickInterpolation();
    EXPECT_GT(Get(t, 18).pos.x, 3.5);
    EXPECT_FALSE(Get(t, 18).arrowStopped);
    t.AddEntity(18, 18, "minecraft:arrow", {0, 4, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(18, {-1, 0, 0});
    EXPECT_NEAR(Get(t, 18).flightAngles.x, 90, 1e-4);
    EXPECT_EQ(Get(t, 18).arrowShakeTicks, 0);
}

TEST(ActorLerp, PearlsStartToFallAfterOneTick) {
    // A straight-up flight can have a zero velocity for exactly one tick.
    EntityTracker t;
    t.AddEntity(19, 19, "minecraft:ender_pearl", {0, 1, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(19, {0, 0.025f, 0});
    t.TickInterpolation();
    EXPECT_EQ(Get(t, 19).vel.y, 0);
    t.TickInterpolation();
    EXPECT_EQ(Get(t, 19).vel.y, -0.025f);
    t.TickInterpolation();
    EXPECT_EQ(Get(t, 19).pos.y, 1.0f);
}

TEST(ActorLerp, PearlsStayEvenWhenEveryTickIsSent) {
    using Kind = EntityTracker::MoveKind;
    // PocketMine sends the place of a pearl every tick, with a gravity and drag of its own. The network
    // delivers those packets unevenly, which must not show as a change of speed.
    for (const bool motion : {false, true}) {
        EntityTracker t;
        glm::dvec3 pos(0, 200, 0), vel(1.4, 0.5, 0);
        t.AddEntity(21, 21, "minecraft:ender_pearl", pos, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(21, vel);
        const int arrivals[] = {1, 0, 2, 1, 0, 0, 3, 1, 1, 0, 2, 0, 1, 2, 1, 0, 1, 2, 0, 1};
        double slowest = 10, fastest = 0;
        for (int tick = 0; tick < 60; ++tick) {
            for (int i = 0; i < arrivals[tick % 20]; ++i) {
                pos += vel;
                vel = vel * 0.99 - glm::dvec3(0, 0.03, 0);
                t.Move(21, pos, 0, 0, 0, false, Kind::Lerp);
                if (motion)
                    t.SetMotion(21, vel);
            }
            const double before = Get(t, 21).pos.x;
            t.TickInterpolation();
            const double step = (Get(t, 21).pos.x - before) / vel.x;
            if (tick > 2) {
                slowest = std::min(slowest, step);
                fastest = std::max(fastest, step);
            }
        }
        EXPECT_GT(slowest, 0.6) << motion;
        EXPECT_LT(fastest, 1.4) << motion;
        EXPECT_LT(glm::distance(Get(t, 21).pos, pos), 4.0) << motion;
    }
}

TEST(ActorLerp, FlightWaitsForMissingTerrain) {
    // A later unavailable column must neither rewind flight nor count as an impact.
    for (const char* type : {"minecraft:tnt", "minecraft:snowball"}) {
        EntityTracker t;
        bool ready = false;
        t.SetPredictionTerrain({[&](int cx, int) {
                                    return cx == 0 || ready;
                                },
                                {}});
        t.SetItemCollider([](double, double, double, double, double, double) {
            return false;
        });
        t.AddEntity(20, 20, type, {13.5, 5, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(20, {1.5, 0, 0});
        t.TickInterpolation();
        EXPECT_EQ(Get(t, 20).pos.x, 15);
        t.TickInterpolation();
        EXPECT_EQ(Get(t, 20).pos.x, 15);
        EXPECT_FALSE(Get(t, 20).projBlocked);
        ready = true;
        t.TickInterpolation();
        EXPECT_GT(Get(t, 20).pos.x, 16);
    }
}

TEST(ActorLerp, TntMatchesSparseServerUpdates) {
    using Kind = EntityTracker::MoveKind;
    // Gravity precedes displacement for TNT. Invert a sparse server interval
    // and ensure neither gravity nor the horizontal drag is applied twice.
    EntityTracker t;
    t.SetItemCollider([](double, double, double, double, double, double) {
        return false;
    });
    t.AddEntity(21, 21, "minecraft:tnt", {0.5, 10, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(21, {0.02f, 0.2f, 0});
    t.TickInterpolation();
    const auto first = Get(t, 21);
    EXPECT_NEAR(first.pos.y, 10.16, 1e-6);
    EXPECT_EQ(first.vel.y, (0.2f - 0.04f) * 0.98f);
    t.Move(21, first.pos, 0, 0, 0, false, Kind::Lerp);
    auto server = first.pos;
    glm::vec3 velocity(1, 0.2f, 0);
    for (int i = 0; i < 5; ++i) {
        velocity.y -= 0.04f;
        server += velocity;
        velocity *= 0.98f;
        t.TickInterpolation();
    }
    t.Move(21, server, 0, 0, 0, false, Kind::Lerp);
    EXPECT_LT(glm::length(Get(t, 21).vel - glm::dvec3(velocity)), 1e-6);
    t.TickInterpolation();
    velocity.y -= 0.04f;
    EXPECT_LT(glm::length(Get(t, 21).pos - server - glm::dvec3(velocity)), 1e-6);
}

TEST(ActorLerp, ArrowAnglesComeFromTheirMotion) {
    EntityTracker t;
    t.AddEntity(22, 22, "minecraft:arrow", {0, 8, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
    t.SetMotion(22, {0, 0, 1});
    t.TickInterpolation();
    t.TickInterpolation();
    const auto e = Get(t, 22);
    EXPECT_NEAR(e.flightAngles.y, 2.8913f, 0.001f);
    EXPECT_EQ(e.prevFlightAngles, e.flightAngles);
}

TEST(ActorLerp, RuntimeIdsRemainStableUntilMembershipChanges) {
    EntityTracker t;
    auto empty = t.SnapshotRuntimeIds();
    EXPECT_TRUE(empty->empty());
    t.AddPlayer(1, 101, "player", "Player", {0, 64, 0}, 0, 0, 0, 0, "");
    auto first = t.SnapshotRuntimeIds();
    ASSERT_EQ(first->size(), 1);
    EXPECT_EQ(first->front(), 1);
    EXPECT_EQ(first, t.SnapshotRuntimeIds());
    t.Remove(101);
    t.AddPlayer(2, 102, "next", "Next", {0, 64, 0}, 0, 0, 0, 0, "");
    auto next = t.SnapshotRuntimeIds();
    ASSERT_EQ(next->size(), 1);
    EXPECT_EQ(next->front(), 2);
    EXPECT_EQ(first->front(), 1);
    EXPECT_TRUE(empty->empty());
}
