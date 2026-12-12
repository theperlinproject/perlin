#include "client/systems/model/EntityTracker.hpp"

#include "world/movement/PlayerPhysics.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace perlin::entity;

static int checks = 0, failures = 0;
#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        ++checks;                                                                                            \
        if (!(condition)) {                                                                                  \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition);                                \
            ++failures;                                                                                      \
        }                                                                                                    \
    } while (0)

static bool Near(double a, double b) {
    return std::fabs(a - b) < 1e-9;
}

static Entity Get(const EntityTracker& t, uint64_t rid) {
    Entity e;
    t.Find(rid, e);
    return e;
}

int main() {
    {
        Entity e;
        e.prevPos = {0, 3, 0};
        e.pos = {2, 3, 0};
        CHECK(e.InterpolatedPosition(0.5) == glm::dvec3(1, 3, 0));
        e.pos = {20, 5, 0};
        CHECK(e.InterpolatedPosition(0.5) == e.pos);
    }
    {
        EntityTracker t;
        t.AddPlayer(1, 101, "player", "Player", {0, 64, 0}, 0, 0, 0, 0, "");
        t.SetBoundingBox(1, -1.0f, 0.6f);
        CHECK(!Get(t, 1).NoBox());
        CHECK(Get(t, 1).boxHeight == 0.6f);
        t.SetBoundingBox(1, 0.0f, -1.0f);
        CHECK(Get(t, 1).NoBox());
        t.SetBoundingBox(1, 0.6f, -1.0f);
        CHECK(!Get(t, 1).NoBox());
        CHECK(Get(t, 1).boxHeight == 0.6f);
    }
    {
        EntityTracker t;
        t.AddEntity(1, 101, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.AddEntity(2, 102, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        const uint64_t targets[] = {1, 3, 99, 1};
        const auto first = std::make_shared<const ServerAnimation>(
            ServerAnimation{"animation.test.first", "test", {}, {}, 0.25f});
        t.PlayServerAnimation(targets, 3, first);
        CHECK(Get(t, 1).serverAnimations == ServerAnimations{first});
        CHECK(Get(t, 2).serverAnimations.empty());
        CHECK(t.LocalServerAnimations() == ServerAnimations{first});
        CHECK(t.Count() == 2);

        const auto second = std::make_shared<const ServerAnimation>(
            ServerAnimation{"animation.test.second", "test", "animation.test.first", {}, 0.5f});
        t.PlayServerAnimation(targets, 3, second);
        CHECK((Get(t, 1).serverAnimations == ServerAnimations{first, second}));
        const auto repeated = std::make_shared<const ServerAnimation>(*first);
        t.PlayServerAnimation(targets, 3, repeated);
        CHECK((Get(t, 1).serverAnimations == ServerAnimations{second, repeated}));
        t.Remove(101);
        t.AddEntity(1, 105, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        CHECK(Get(t, 1).serverAnimations.empty());
        t.Clear();
        CHECK(t.LocalServerAnimations().empty());
    }
    using Kind = EntityTracker::MoveKind;
    {
        EntityTracker t;
        t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.TickInterpolation();

        t.Move(1, {3, 0, 0}, 0, 90, 90, true, Kind::Lerp);
        CHECK(Near(Get(t, 1).pos.x, 0));
        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 1));
        CHECK(Near(Get(t, 1).prevPos.x, 0));
        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 2));
        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 3));
        CHECK(std::fabs(Get(t, 1).yaw - 90.0f) < 1e-4f);
        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 3));
        CHECK(Near(Get(t, 1).prevPos.x, 3));
    }
    {

        EntityTracker t;
        t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.TickInterpolation();
        t.Move(1, {3, 0, 0}, 0, 0, 0, true, Kind::Lerp);
        t.TickInterpolation();
        t.Move(1, {7, 0, 0}, 0, 0, 0, true, Kind::Lerp);
        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 3));
    }
    {

        EntityTracker t;
        t.AddEntity(1, 1, "minecraft:zombie", {0, 5, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.TickInterpolation();
        const double x = 4;
        t.MoveDelta(1, &x, nullptr, nullptr, nullptr, nullptr, nullptr, true, false, 4);
        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 1));
        CHECK(Near(Get(t, 1).pos.y, 5));
    }
    {

        EntityTracker t;
        t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.TickInterpolation();
        const double a = 3, b = 9;
        t.MoveDelta(1, &a, nullptr, nullptr, nullptr, nullptr, nullptr, true, false, 0, true);
        t.MoveDelta(1, &b, nullptr, nullptr, nullptr, nullptr, nullptr, true, false, 0, false);
        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 1));
        t.TickInterpolation();
        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 3));

        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 9));
    }
    {

        EntityTracker t;
        t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.TickInterpolation();
        t.Move(1, {10, 0, 0}, 0, 0, 0, true, Kind::Teleport);
        CHECK(Near(Get(t, 1).pos.x, 10));
        t.Move(1, {10.3, 0, 0}, 0, 0, 0, true, Kind::Teleport);
        CHECK(Near(Get(t, 1).pos.x, 10));
        t.TickInterpolation();
        CHECK(Near(Get(t, 1).pos.x, 10.1));
    }
    {

        EntityTracker t;
        t.AddEntity(1, 1, "minecraft:zombie", {0, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.Move(1, {2, 0, 0}, 0, 0, 0, true, Kind::Lerp);
        CHECK(Near(Get(t, 1).pos.x, 2));
    }
    {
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
        CHECK(before.hasQueued);
        t.RotateHead(1, 10, 135, false);
        const Entity head = Get(t, 1);
        CHECK(head.pos == before.pos && head.prevPos == before.prevPos && head.netPos == before.netPos);
        CHECK(head.yaw == before.yaw && head.netYaw == before.netYaw);
        CHECK(head.lerp.steps == before.lerp.steps && head.lerp.pos == before.lerp.pos &&
              head.lerp.yaw == before.lerp.yaw && head.lerp.forceCompletion == before.lerp.forceCompletion);
        CHECK(head.hasQueued && head.queued.steps == before.queued.steps &&
              head.queued.pos == before.queued.pos && head.queued.yaw == before.queued.yaw);
        CHECK(head.pitch == 10 && head.headYaw == 135 && !head.onGround);
        for (int tick = 0; tick < 9; ++tick) {
            t.TickInterpolation();
            const Entity rotated = Get(t, 1), control = Get(t, 2);
            CHECK(rotated.pos == control.pos && rotated.yaw == control.yaw);
            CHECK(rotated.pitch == 10 && rotated.headYaw == 135);
        }
    }
    {
        EntityTracker t;
        t.AddEntity(2, 2, "minecraft:arrow", {0, 10, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(2, {1.0, 0.0, 0.0}, false);
        t.TickInterpolation();
        CHECK(Near(Get(t, 2).pos.x, 1));
        t.TickInterpolation();
        CHECK(Get(t, 2).pos.x == 1.99f);
        CHECK(Get(t, 2).pos.y == 9.95f);
        t.Move(2, {2.1, 9.9, 0}, 0, 0, 0, true, Kind::Lerp);
        t.TickInterpolation();
        CHECK(Near(Get(t, 2).pos.x, 2.1));
        CHECK(Near(Get(t, 2).pos.y, 9.9));
        t.TickInterpolation();
        CHECK(Near(Get(t, 2).pos.x, 2.1));
    }
    {
        EntityTracker t;
        t.AddItem(3, 3, {0, 5, 0}, "minecraft:stone", 1, 0, 0, false);
        t.SetMotion(3, {0, 0, 0});
        t.TickInterpolation();
        t.Move(3, {0.5, 5, 0}, 0, 0, 0, false, Kind::Lerp);
        CHECK(Near(Get(t, 3).pos.x, 0));
        t.TickInterpolation();
        CHECK(Near(Get(t, 3).pos.x, 0.5));
        CHECK(Near(Get(t, 3).prevPos.x, 0));
    }
    {
        EntityTracker t;
        t.AddEntity(1, 1, "minecraft:zombie", {4, 0, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.AddItem(5, 50, {0, 0, 0}, "minecraft:stone", 1, 0, 0, false);
        t.Pickup(5, 1);
        t.Remove(50);
        Entity flying;
        CHECK(t.Find(5, flying));
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        std::vector<Entity> seen;
        t.Snapshot(seen);
        for (const Entity& e : seen)
            if (e.runtimeId == 5) {
                CHECK(e.pos.x > 0.0 && e.pos.x < 4.0);
                CHECK(e.scale > 0.0f && e.scale < 1.0f);
            }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        t.Snapshot(seen);
        CHECK(!t.Find(5, flying));
        CHECK(t.Find(1, flying));
    }
    {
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
        CHECK(t.Find(6, reused) && reused.scale == 1.0f && Near(reused.pos.x, 2));
    }
    // A falling block between the server's corrections (sent every 5 ticks) keeps falling on the
    // client along the same path as the server's tick, so it moves every tick.
    {
        EntityTracker t;
        t.SetItemCollider([](double, double y0, double, double, double, double) {
            return y0 < 0.0;
        });
        t.AddEntity(9, 9, "minecraft:falling_block", {0.5, 20, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
        double y = 20, vy = 0, last = Get(t, 9).pos.y;
        bool movedEveryTick = true, onPath = true;
        for (int tick = 1; tick <= 40; tick++) {
            vy = (vy - 0.04) * 0.98;
            y = std::max(0.0, y + vy);
            t.TickInterpolation();
            if (tick % 5 == 0)
                t.Move(9, {0.5, y, 0.5}, 0, 0, 0, false, Kind::Lerp);
            const double now = Get(t, 9).pos.y;
            if (y > 0.0 && !(now < last))
                movedEveryTick = false;
            if (std::fabs(now - y) > 1e-3 && std::getenv("LERP_DEBUG"))
                std::printf("tick %d server %.6f client %.6f\n", tick, y, now);
            if (std::fabs(now - y) > 1e-3)
                onPath = false;
            last = now;
        }
        CHECK(movedEveryTick);
        CHECK(onPath);
        CHECK(Get(t, 9).pos.y >= 0.0);
        // A late correction is eased in, not jumped to.
        t.Move(9, {0.5, Get(t, 9).pos.y + 0.5, 0.5}, 0, 0, 0, false, Kind::Lerp);
        const double before = Get(t, 9).pos.y;
        t.TickInterpolation();
        CHECK(Get(t, 9).pos.y - before < 0.4);
    }
    // Real tracker regressions: sparse motion updates, ground anchor, and impacts.
    {
        EntityTracker t;
        t.SetItemCollider([](double x0, double y0, double, double x1, double, double) {
            return y0 < 0 || (x0 < 5.125 && x1 > 5.0);
        });
        t.AddEntity(10, 10, "minecraft:arrow", {0, 3, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(10, {0.7, 0.2, 0});
        for (int i = 0; i < 6; ++i)
            t.TickInterpolation();
        CHECK(Get(t, 10).pos.x > 4.0);
        double before = Get(t, 10).pos.x;
        float yaw = 50;
        t.MoveDelta(10, nullptr, nullptr, nullptr, nullptr, &yaw, nullptr, false);
        t.TickInterpolation();
        CHECK(Get(t, 10).pos.x > before);
        for (int i = 0; i < 6; ++i)
            t.TickInterpolation();
        CHECK(Get(t, 10).pos.x < 5.0 && Get(t, 10).pos.x > 4.99);
        t.ArrowShake(10);
        const auto impacted = Get(t, 10).pos;
        t.TickInterpolation();
        CHECK(Near(Get(t, 10).pos.x, impacted.x));
        t.SetMotion(10, {-1, 0.1, 0}, false);
        t.TickInterpolation();
        CHECK(Get(t, 10).pos.x < impacted.x - .9);
    }
    {
        EntityTracker t;
        t.SetItemCollider([](double, double y0, double, double, double, double) {
            return y0 < 0.5;
        });
        t.AddEntity(11, 11, "minecraft:tnt", {0, 0.4, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(11, {0, -0.2, 0});
        t.SetFuseLength(11, 12);
        for (int i = 0; i < 10; ++i) {
            t.TickInterpolation();
            CHECK(Get(t, 11).pos.y >= 0.5 && Get(t, 11).pos.y < 0.5001);
        }
        CHECK(Get(t, 11).fuseTicks == 2);
    }
    // Grounded updates cannot push primed TNT into a support between ticks.
    {
        EntityTracker t;
        t.SetItemCollider([](double, double y0, double, double, double, double) {
            return y0 < 1.0;
        });
        t.AddEntity(12, 12, "minecraft:tnt", {0.5, 3.0, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(12, {0, -4.0, 0});
        t.TickInterpolation();
        CHECK(Get(t, 12).pos.y >= 1.0 && Get(t, 12).pos.y < 1.001);
        for (int i = 0; i < 8; ++i) {
            t.Move(12, {0.5, 0.1, 0.5}, 0, 0, 0, true, Kind::Lerp);
            CHECK(Get(t, 12).pos.y >= 1.0 && Get(t, 12).prevPos.y >= 1.0);
            t.SetMotion(12, {0, -0.1, 0});
            t.TickInterpolation();
            CHECK(Get(t, 12).pos.y >= 1.0 && Get(t, 12).pos.y < 1.001);
        }
        t.SetMotion(12, {0, 0.5, 0}, false);
        t.TickInterpolation();
        CHECK(Get(t, 12).pos.y > 1.4);
    }
    {
        EntityTracker t;
        t.AddEntity(13, 13, "minecraft:tnt", {0.5, 4.0, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(13, {0, -1, 0});
        for (int i = 0; i < 10; ++i)
            t.TickInterpolation();
        CHECK(Near(Get(t, 13).pos.y, 4.0));
        t.Move(13, {0.5, 3.0, 0.5}, 0, 0, 0, true, Kind::Lerp);
        t.TickInterpolation();
        CHECK(Near(Get(t, 13).pos.y, 3.0));
    }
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
        CHECK(Get(t, 14).pos.y >= 1.0);
        ready = true;
        t.TickInterpolation();
        CHECK(Get(t, 14).InterpolatedPosition(0.5).y >= 1.0);
    }
    // A real server contact at the bottom of a step must use its own X/Z.
    {
        EntityTracker t;
        t.SetItemCollider([](double x0, double y0, double, double, double, double) {
            return y0 < 0 || (x0 < 1 && y0 < 1);
        });
        t.AddEntity(15, 15, "minecraft:tnt", {0.5, 1, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.TickInterpolation();
        t.Move(15, {1.5, 0, 0.5}, 0, 0, 0, true, Kind::Lerp);
        for (int i = 0; i < 8; ++i)
            t.TickInterpolation();
        CHECK(Near(Get(t, 15).pos.y, 0.0));
    }
    // A resting spawn can be followed by a position-only launch.
    {
        EntityTracker t;
        t.AddEntity(16, 16, "minecraft:arrow", {0, 2, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(16, {});
        t.TickInterpolation();
        t.Move(16, {3, 2, 0}, 0, 0, 0, false, Kind::Lerp);
        t.TickInterpolation();
        CHECK(Get(t, 16).pos.x > 5.9);
    }
    // A block contact is provisional. A server sample across the wall must
    // release the prediction, even when the discrepancy is less than two blocks.
    {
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
        CHECK(!Get(t, 17).projBlocked && Near(Get(t, 17).pos.x, -1));
        ready = true;
        t.TickInterpolation();
        CHECK(Get(t, 17).projBlocked && Near(Get(t, 17).pos.x, 0.01));
        t.Move(17, {0.5, 0.5, 0.5}, 0, 0, 0, false, Kind::Lerp);
        t.TickInterpolation();
        CHECK(!Get(t, 17).projBlocked && Get(t, 17).pos.x > 1.9);
    }
    {
        EntityTracker t;
        t.AddEntity(18, 18, "minecraft:arrow", {0, 4, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(18, {1, 0, 0});
        t.TickInterpolation();
        const auto first = Get(t, 18);
        CHECK(first.flightKnown && first.flightAngles.y == 0 && first.vel.y == -0.05f);
        t.TickInterpolation();
        const auto second = Get(t, 18);
        CHECK(second.prevFlightAngles.y == 0 && std::abs(second.flightAngles.y - 0.57825f) < 0.001f);
        t.Move(18, {2.5, 4, 0}, 0, 0, 0, false, Kind::Lerp);
        t.ArrowShake(18);
        const auto impact = Get(t, 18);
        t.TickInterpolation();
        CHECK(Get(t, 18).pos == impact.pos && Get(t, 18).flightAngles == impact.flightAngles);
        t.Move(18, {2.6, 4, 0}, 0, 0, 0, false, Kind::Lerp);
        t.TickInterpolation();
        CHECK(Get(t, 18).vel == glm::dvec3(0) && Get(t, 18).pos.x == 2.6);
        t.SetMotion(18, {1, 0, 0}, false);
        t.TickInterpolation();
        CHECK(Get(t, 18).pos.x > 3.5 && !Get(t, 18).arrowStopped);
        t.AddEntity(18, 18, "minecraft:arrow", {0, 4, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(18, {-1, 0, 0});
        CHECK(std::abs(Get(t, 18).flightAngles.x - 90) < 1e-4 && Get(t, 18).arrowShakeTicks == 0);
    }
    // A straight-up flight can have a zero velocity for exactly one tick.
    {
        EntityTracker t;
        t.AddEntity(19, 19, "minecraft:ender_pearl", {0, 1, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(19, {0, 0.025f, 0});
        t.TickInterpolation();
        CHECK(Get(t, 19).vel.y == 0);
        t.TickInterpolation();
        CHECK(Get(t, 19).vel.y == -0.025f);
        t.TickInterpolation();
        CHECK(Get(t, 19).pos.y == 1.0f);
    }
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
        CHECK(Get(t, 20).pos.x == 15);
        t.TickInterpolation();
        CHECK(Get(t, 20).pos.x == 15 && !Get(t, 20).projBlocked);
        ready = true;
        t.TickInterpolation();
        CHECK(Get(t, 20).pos.x > 16);
    }
    // Gravity precedes displacement for TNT. Invert a sparse server interval
    // and ensure neither gravity nor the horizontal drag is applied twice.
    {
        EntityTracker t;
        t.SetItemCollider([](double, double, double, double, double, double) {
            return false;
        });
        t.AddEntity(21, 21, "minecraft:tnt", {0.5, 10, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(21, {0.02f, 0.2f, 0});
        t.TickInterpolation();
        const auto first = Get(t, 21);
        CHECK(std::abs(first.pos.y - 10.16) < 1e-6 && first.vel.y == (0.2f - 0.04f) * 0.98f);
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
        CHECK(glm::length(Get(t, 21).vel - glm::dvec3(velocity)) < 1e-6);
        t.TickInterpolation();
        velocity.y -= 0.04f;
        CHECK(glm::length(Get(t, 21).pos - server - glm::dvec3(velocity)) < 1e-6);
    }
    {
        EntityTracker t;
        t.AddEntity(22, 22, "minecraft:arrow", {0, 8, 0}, 0, 0, 0, 0, 1, 0, 0, 0);
        t.SetMotion(22, {0, 0, 1});
        t.TickInterpolation();
        t.TickInterpolation();
        const auto e = Get(t, 22);
        CHECK(std::abs(e.flightAngles.y - 2.8913f) < 0.001f && e.prevFlightAngles == e.flightAngles);
    }
    std::printf("ActorLerp: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
