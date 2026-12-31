#include "client/systems/player/HeldBuild.hpp"
#include "client/systems/blocks/BlockUse.hpp"

#include <gtest/gtest.h>
#include <array>
#include <cmath>
#include <map>

using namespace perlin;

namespace {
    constexpr physics::Box kCube{0, 0, 0, 1, 1, 1};
    constexpr physics::Box kSlab{0, 0, 0, 1, 0.5, 1};
}

TEST(HeldBuild, RepeatsAlongALine) {
    constexpr int64_t ms = 1000000;
    heldbuild::HeldBuild build;
    heldbuild::Hit hit{true, {{0, 0, 0}, 5}, {1, 0.5f, 0.5f}};
    const auto solid = [](glm::ivec3) {
        return false;
    };
    const glm::vec3 eye{0.5f, 2, 0.5f}, movement{0.2f, 0, 0};
    build.Start(20, true);
    build.Built({1, 0, 0}, true, 1000 * ms, false);

    // Without a line the delay is 300 ms. An early poll must not consume the tick.
    EXPECT_FALSE(build.Next(hit, eye, movement, movement, false, 1300 * ms - 1, 26, solid));
    EXPECT_FALSE(build.Next(hit, eye, movement, movement, false, 1300 * ms, 26, solid));
    const auto repeat = build.Next(hit, eye, movement, movement, false, 1300 * ms + 1, 26, solid);
    ASSERT_TRUE(repeat);
    EXPECT_EQ(repeat->support, glm::ivec3(1, 0, 0));
    EXPECT_EQ(repeat->face, 5);
    build.Built({2, 0, 0}, true, 1300 * ms + 1, true);

    EXPECT_FALSE(build.Next(hit, eye, movement, movement, false, 1310 * ms, 26, solid));

    hit.point = {3.5f, 0.5f, 0.5f};
    EXPECT_FALSE(build.Next(hit, eye, movement, movement, false, 1480 * ms, 28, solid));
    const auto line = build.Next(hit, eye, movement, movement, false, 1481 * ms, 29, solid);
    ASSERT_TRUE(line);
    EXPECT_EQ(line->support, glm::ivec3(2, 0, 0));
    EXPECT_EQ(line->face, 5);
    build.Built({3, 0, 0}, true, 1481 * ms, true);
    hit.point = {1, 0.5f, 0.5f};
    EXPECT_FALSE(build.Next(hit, eye, movement, movement, false, 2050 * ms, 30, solid));
    build.Stop();

    build.Start(40, false);
    hit.target = {{10, 0, 0}, 1};
    hit.point = {10.5f, 1, 0.5f};
    EXPECT_FALSE(build.Next(hit, eye, {}, {}, false, 2000 * ms, 40, solid));
    const auto retry = build.Next(hit, eye, {}, {}, false, 2000 * ms, 41, solid);
    ASSERT_TRUE(retry);
    EXPECT_EQ(retry->support, hit.target.support);
    EXPECT_EQ(retry->face, 1);
    build.Built({10, 1, 0}, true, 2000 * ms, true);

    hit.target = {{20, 0, 0}, 1};
    EXPECT_FALSE(build.Next(hit, eye, {}, {}, false, 2300 * ms, 42, solid));
    const auto apart = build.Next(hit, eye, {}, {}, false, 2300 * ms + 1, 43, solid);
    ASSERT_TRUE(apart);
    EXPECT_EQ(apart->support, glm::ivec3(20, 0, 0));
    EXPECT_EQ(apart->face, 1);
    build.Built({20, 1, 0}, false, 2300 * ms + 1, true);

    const auto grass = [](glm::ivec3 p) {
        return p == glm::ivec3(30, 0, 0);
    };
    hit.target = {{30, 0, 0}, 4};
    EXPECT_FALSE(build.Next(hit, eye, {}, {}, false, 2500 * ms + 1, 44, grass));
    const auto over = build.Next(hit, eye, {}, {}, false, 2500 * ms + 2, 45, grass);
    ASSERT_TRUE(over);
    EXPECT_EQ(over->support, glm::ivec3(30, 0, 0));
    EXPECT_EQ(over->face, 1);
    build.Built({30, 0, 0}, true, 2500 * ms + 2, true);

    hit.target = {{40, 0, 0}, 1};
    EXPECT_FALSE(build.Next(hit, eye, {0, 0, 0.2f}, {}, true, 2800 * ms + 2, 46, solid));
    const auto sneak = build.Next(hit, eye, {0, 0, 0.2f}, {}, true, 2800 * ms + 3, 47, solid);
    ASSERT_TRUE(sneak);
    EXPECT_EQ(sneak->support, glm::ivec3(40, 0, 0));
    EXPECT_EQ(sneak->face, 3);

    EXPECT_EQ(heldbuild::FacingFromVec({0.2f, 0, 0.2f}), 3);
    EXPECT_EQ(heldbuild::FacingFromVec({-0.2f, 0.2f, 0}), 2);
    EXPECT_EQ(heldbuild::FacingFromVec({0, -0.3f, 0.2f}), 0);
    EXPECT_TRUE(heldbuild::SegmentHitsCell({0.5f, 2, 0.5f}, {3.5f, 0.5f, 0.5f}, {3, 0, 0}));
    EXPECT_FALSE(heldbuild::SegmentHitsCell({0.5f, 2, 0.5f}, {1, 0.5f, 0.5f}, {3, 0, 0}));
}

TEST(HeldBuild, BridgesOverTheEdge) {
    constexpr int64_t ms = 1000000;
    EXPECT_EQ(heldbuild::BridgeFace({0.5, -0.8, 0.1}), 5);
    EXPECT_EQ(heldbuild::BridgeFace({-0.5, -0.8, 0.1}), 4);
    EXPECT_EQ(heldbuild::BridgeFace({0.1, -0.8, -0.5}), 2);
    EXPECT_EQ(heldbuild::BridgeFace({0.1, -0.8, 0.5}), 3);
    EXPECT_EQ(heldbuild::BridgeFace({0, -1, 0}), 3);
    EXPECT_EQ(heldbuild::BridgeFace({-1e-8, -1, 0}), 4);
    EXPECT_EQ(heldbuild::BridgeFace({0.5, -0.8, -0.5}), 2);
    EXPECT_EQ(heldbuild::BridgeFace({0.500000001, -0.8, 0.5}), 3);
    EXPECT_FALSE(heldbuild::BridgeFace({0.5, -0.7f, 0}));
    EXPECT_EQ(heldbuild::BridgeFace({0.5, std::nextafter(-0.7f, -1.0f), 0}), 5);
    EXPECT_FALSE(heldbuild::BridgeFace({0.9, -0.3, 0}));

    heldbuild::HeldBuild bridge;
    heldbuild::Hit edge{true, {{0, 0, 0}, 5}, {2, -1, 0.5f}, true};
    const auto solid = [](glm::ivec3) {
        return false;
    };
    const glm::vec3 step{0.25f, 0, 0};
    bridge.Start(20, true);
    bridge.Built({1, 0, 0}, true, 1000 * ms, false);
    const auto advance = [&](int tick) {
        return bridge.Next(edge, {1.5f, 2.62f, 0.5f}, step, step, false, tick * 50 * ms, tick, solid);
    };
    // Walking onto an assisted support cannot start a line, even after 300 ms.
    EXPECT_FALSE(advance(23));
    edge.target.support.x = 1;
    EXPECT_FALSE(advance(24));
    EXPECT_FALSE(advance(27));
    edge.assist = false;
    auto second = advance(27);
    ASSERT_TRUE(second);
    EXPECT_EQ(second->support, edge.target.support);
    EXPECT_EQ(second->face, 5);
    bridge.Built({2, 0, 0}, true, 1350 * ms, true);
    EXPECT_FALSE(advance(27));

    // An assisted hit must neither redirect nor clear a locked line.
    edge.assist = true;
    edge.target = {{1, 0, 0}, 3};
    edge.point = {1.5f, 1, 0.5f};
    EXPECT_FALSE(advance(31));
    edge.point = {3.5f, 0.5f, 0.5f};
    const auto third = advance(31);
    ASSERT_TRUE(third);
    EXPECT_EQ(third->support, glm::ivec3(2, 0, 0));
    EXPECT_EQ(third->face, 5);
    bridge.Stop();
    bridge.Start(36, false);
    edge.block = false;
    EXPECT_FALSE(advance(37));
    edge.block = true;
    EXPECT_FALSE(advance(45));
    edge.assist = false;
    EXPECT_TRUE(advance(45).has_value());
}

TEST(HeldBuild, ReplacedPlantBecomesTheSupport) {
    constexpr int64_t ms = 1000000;
    heldbuild::HeldBuild build;
    const glm::vec3 eye{0.5f, 2, 0.5f}, step{0.2f, 0, 0};
    const auto grass = [](glm::ivec3 cell) {
        return cell == glm::ivec3(1, 0, 0);
    };
    heldbuild::Hit hit{true, {{1, 0, 0}, 5}, {1, 0.5f, 0.5f}};
    build.Start(1, false);
    const auto replacement = build.Next(hit, eye, {}, {}, false, 500 * ms, 10, grass);
    ASSERT_TRUE(replacement);
    EXPECT_EQ(replacement->face, 1);
    build.Built({1, 0, 0}, true, 500 * ms, true);

    // A replaced plant is the new support. The cell above it is still air.
    const auto solid = [](glm::ivec3) {
        return false;
    };
    const auto next = build.Next(hit, eye, step, step, false, 900 * ms, 18, solid);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->support, glm::ivec3(1, 0, 0));
    EXPECT_EQ(next->face, 5);

    // Bedrock 1.26.70 fixes the line at the first attempt, also when the player stood in the way.
    hit.target.face = 3;
    hit.point = {1.5f, 0.5f, 1};
    EXPECT_FALSE(build.Next(hit, eye, {}, {}, false, 1000 * ms, 20, solid));
    hit.point = {2.5f, 0.5f, 0.5f};
    const auto retry = build.Next(hit, eye, {}, {}, false, 1000 * ms, 21, solid);
    ASSERT_TRUE(retry) << "the wait does not start again after a refused attempt";
    EXPECT_EQ(retry->support, glm::ivec3(1, 0, 0));
    EXPECT_EQ(retry->face, 5);
}

TEST(HeldBuild, SneakingKeepsTheLineButDoesNotMoveItOn) {
    constexpr int64_t ms = 1000000;
    heldbuild::HeldBuild build;
    const auto solid = [](glm::ivec3) {
        return false;
    };
    const glm::vec3 eye{0.5f, 2, 0.5f}, step{0.2f, 0, 0};
    heldbuild::Hit hit{true, {{0, 0, 0}, 5}, {1, 0.5f, 0.5f}};
    build.Start(1, true);
    build.Built({1, 0, 0}, true, 1000 * ms, false);
    ASSERT_TRUE(build.Next(hit, eye, step, step, false, 1400 * ms, 10, solid));
    build.Built({2, 0, 0}, true, 1400 * ms, true);

    hit.point = {3.5f, 0.5f, 0.5f};
    const auto sneaking = build.Next(hit, eye, step, step, true, 1800 * ms, 20, solid);
    ASSERT_TRUE(sneaking);
    EXPECT_EQ(sneaking->support, glm::ivec3(2, 0, 0));
    build.Built({3, 0, 0}, true, 1800 * ms, true);

    hit.point = {4.5f, 0.5f, 0.5f};
    const auto after = build.Next(hit, eye, step, step, false, 2200 * ms, 30, solid);
    ASSERT_TRUE(after) << "the ray to the next cell passes the cell of the line";
    EXPECT_EQ(after->support, glm::ivec3(2, 0, 0));
}

TEST(HeldBuild, TurningBlocksKeepTheFirstClick) {
    heldbuild::HeldBuild build;
    const glm::dvec3 first{1, 0.8, 0.5}, later{2, 0.1, 0.5};
    build.Start(1, true);
    EXPECT_EQ(build.ClickPoint(first, true), first);
    build.Built({1, 0, 0}, true, 1000, false, first);
    build.Built({2, 0, 0}, true, 2000, true, later);
    EXPECT_EQ(build.ClickPoint(later, true), first);
    EXPECT_EQ(build.ClickPoint(later, false), later);
    build.Stop();
    EXPECT_EQ(build.ClickPoint(later, true), later);
    EXPECT_TRUE(heldbuild::TurnsWithClick("minecraft:vertical_half"));
    EXPECT_TRUE(heldbuild::TurnsWithClick("weirdo_direction"));
    EXPECT_FALSE(heldbuild::TurnsWithClick("pillar_axis"));
}

TEST(HeldBuild, TheFirstClickDecidesWhatTheHeldButtonDoes) {
    constexpr int64_t ms = 1000000;
    heldbuild::HeldBuild build;
    const heldbuild::Hit door{true, {{1, 0, 0}, 5}, {2, 0.5f, 0.5f}};
    const auto solid = [](glm::ivec3) {
        return false;
    };
    const auto poll = [&](int64_t now, uint64_t tick) {
        return build.Next(door, {1.5f, 2, 0.5f}, {}, {}, false, now, tick, solid, true);
    };
    build.Start(20, true);
    EXPECT_TRUE(build.MayBuild());
    build.Used(1000 * ms, false);
    EXPECT_FALSE(build.MayBuild()) << "a click that opened a door places nothing until the button is up";
    EXPECT_FALSE(poll(1050 * ms, 21)) << "an opened door is not clicked again at once";
    EXPECT_FALSE(poll(1300 * ms, 26));
    EXPECT_TRUE(poll(1300 * ms + 1, 26));
    build.Used(1300 * ms + 1, true);

    build.Start(40, true);
    build.Built({1, 0, 0}, true, 3000 * ms, false);
    EXPECT_TRUE(build.MayBuild());
    EXPECT_TRUE(build.BuildsOnUsableBlocks()) << "a line of blocks goes on over a door";
    build.Used(3400 * ms, true);
    EXPECT_TRUE(build.MayBuild()) << "only the first click counts";

    build.Start(60, true);
    build.Used(4000 * ms, false);
    build.Stop();
    EXPECT_TRUE(build.MayBuild()) << "a new press may build, also when it began with another item";
}

TEST(HeldBuild, FastPlayersBuildFaster) {
    for (bool creative : {false, true}) {
        constexpr int64_t ms = 1000000;
        heldbuild::HeldBuild build;
        const heldbuild::Hit hit{true, {{1, 0, 0}, 5}, {2, 0.5f, 0.5f}};
        const glm::vec3 step{0.6f, 0, 0}; // 12 blocks/s
        const auto solid = [](glm::ivec3) {
            return false;
        };
        build.Start(20, true);
        build.Built({1, 0, 0}, false, 1000 * ms, false);
        const auto poll = [&](int64_t now) {
            return build.Next(hit, {1.5f, 2, 0.5f}, step, step, false, now, 22, solid, creative);
        };
        const auto deadline = (1000 + (creative ? 75 : 100)) * ms;
        EXPECT_FALSE(poll(deadline - 1));
        EXPECT_FALSE(poll(deadline));
        EXPECT_TRUE(poll(deadline + 1));
        EXPECT_FALSE(poll(deadline + 2));
    }
}

TEST(HeldBuild, ReplaceableCells) {
    EXPECT_TRUE(blockuse::IsReplaceableCell(true, 0, ""));
    EXPECT_TRUE(blockuse::IsReplaceableCell(true, 1, "minecraft:air"));
    EXPECT_TRUE(blockuse::IsReplaceableCell(true, 2, "minecraft:water"));
    EXPECT_TRUE(blockuse::IsReplaceableCell(true, 3, "minecraft:short_grass"));
    EXPECT_FALSE(blockuse::IsReplaceableCell(false, 0, "minecraft:air"));
    EXPECT_FALSE(blockuse::IsReplaceableCell(false, 2, "minecraft:water"));
    EXPECT_FALSE(blockuse::IsReplaceableCell(true, 4, ""));
    EXPECT_FALSE(blockuse::IsReplaceableCell(true, 5, "minecraft:stone"));
}

TEST(HeldBuild, SlabsStairsAndPillarsFollowTheClick) {
    EXPECT_TRUE(blockuse::IsUpperSlabPlacement(0, 0));
    EXPECT_FALSE(blockuse::IsUpperSlabPlacement(1, 1));
    for (int face = 2; face <= 5; ++face) {
        EXPECT_FALSE(blockuse::IsUpperSlabPlacement(face, 0.499f));
        EXPECT_FALSE(blockuse::IsUpperSlabPlacement(face, 0.5f));
        EXPECT_TRUE(blockuse::IsUpperSlabPlacement(face, 0.501f));
    }
    EXPECT_TRUE(blockuse::IsUpsideDownStairPlacement(0, 0, false));
    EXPECT_FALSE(blockuse::IsUpsideDownStairPlacement(1, 0.9f, false));
    EXPECT_TRUE(blockuse::IsUpsideDownStairPlacement(1, 0.1f, true));
    EXPECT_FALSE(blockuse::IsUpsideDownStairPlacement(2, 0.5f, false));
    EXPECT_TRUE(blockuse::IsUpsideDownStairPlacement(2, 0.501f, false));
    EXPECT_TRUE(blockuse::IsUpsideDownStairPlacement(5, 0.2f, true));
    EXPECT_EQ(blockuse::StairDirection(0), 2);
    EXPECT_EQ(blockuse::StairDirection(44.9f), 2);
    EXPECT_EQ(blockuse::StairDirection(45), 1);
    EXPECT_EQ(blockuse::StairDirection(90), 1);
    EXPECT_EQ(blockuse::StairDirection(180), 3);
    EXPECT_EQ(blockuse::StairDirection(270), 0);
    EXPECT_EQ(blockuse::StairDirection(-45), 2);
    EXPECT_EQ(blockuse::StairDirection(-90), 0);
    EXPECT_EQ(blockuse::StairDirection(-180), 3);
    for (int face = 0; face < 6; ++face)
        EXPECT_EQ(blockuse::PillarAxis(face), (face < 2 ? 0 : face < 4 ? 2 : 1));
}

TEST(HeldBuild, BlocksDoNotOverlapTheBody) {
    physics::State standing;
    standing.x = 0.5;
    standing.y = 0.0;
    standing.z = 0.5;
    EXPECT_TRUE(heldbuild::OverlapsBody({0, 0, 0}, {kCube}, physics::BoundingBox(standing, false)));
    EXPECT_TRUE(heldbuild::OverlapsBody({0, 1, 0}, {kCube}, physics::BoundingBox(standing, false)));
    physics::State jumping = standing;
    jumping.y = 0.42;
    EXPECT_TRUE(heldbuild::OverlapsBody({0, 0, 0}, {kCube}, physics::BoundingBox(jumping, false)));

    jumping.y = 1.0;
    EXPECT_FALSE(heldbuild::OverlapsBody({0, 0, 0}, {kCube}, physics::BoundingBox(jumping, false)));

    EXPECT_FALSE(heldbuild::OverlapsBody({0, -1, 0}, {kCube}, physics::BoundingBox(standing, false)));
    EXPECT_FALSE(heldbuild::OverlapsBody({1, 0, 0}, {kCube}, physics::BoundingBox(standing, false)));

    EXPECT_TRUE(heldbuild::OverlapsBody({0, 0, 0}, {kSlab}, physics::BoundingBox(standing, false)));
}
