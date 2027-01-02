#include "client/systems/actor/EntityTracker.hpp"
#include "client/systems/renderer/DynamicLights.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <random>
#include <tuple>
using namespace perlin;
TEST(CollisionSnapshot, MatchesTheFullSnapshot) {
    entity::EntityTracker tracker;
    std::mt19937 rng(7420);
    for (uint64_t i = 1; i <= 2048; ++i) {
        const unsigned kind = i % 8;
        const std::string type = kind == 1   ? "minecraft:falling_block"
                                 : kind == 2 ? "minecraft:cushion"
                                             : "minecraft:zombie";
        const glm::dvec3 pos(double(i), 64, -double(i));
        if (kind == 0)
            tracker.AddPlayer(i, i, "uuid" + std::to_string(i), "name" + std::to_string(i), pos, 0, 0, 0, 0,
                              "minecraft:torch");
        else if (kind == 7)
            tracker.AddItem(i, i, pos, "minecraft:glowstone", 1, 0, 0, false);
        else
            tracker.AddEntity(i, i, type, pos, 0, 0, 0, kind == 3 ? entity::flag::Stackable : 0, 1, 0, 0, 0);
        if (kind == 4)
            tracker.SetAttribute(i, "minecraft:health", 0, 20, 20);
        if (i % 3 == 0)
            tracker.SetBoundingBox(i, 0.6f, 1.8f);
        else if (i % 3 == 1)
            tracker.SetBoundingBox(i, -1.0f, 0.75f);
        tracker.SetNameTag(i, std::string(64, 'x'));
        for (int j = 0; j < 8; ++j)
            tracker.SetPropertyText(i, "key" + std::to_string(j), std::string(80, 'y'));
    }
    std::vector<entity::Entity> full;
    std::vector<entity::CollisionActor> compactActors;
    for (int pass = 0; pass < 20; ++pass) {
        tracker.Snapshot(full);
        tracker.SnapshotCollision(compactActors);
        size_t n = 0;
        for (const auto& e : full) {
            const bool mob = e.isPlayer || e.attributes.contains("minecraft:health");
            const bool stack = e.Has(entity::flag::Stackable), fall = e.type == "minecraft:falling_block",
                       cush = e.type == "minecraft:cushion";
            if (!mob && !stack && !fall && !cush)
                continue;
            EXPECT_LT(n, compactActors.size());
            const auto& a = compactActors[n++];
            EXPECT_EQ(a.runtimeId, e.runtimeId);
            EXPECT_EQ(a.uniqueId, e.uniqueId);
            EXPECT_EQ(a.pos, e.pos);
            EXPECT_EQ(a.boxWidth, (e.boxWidth < 0.0f ? 0.0f : e.boxWidth));
            EXPECT_EQ(a.boxHeight, (e.boxHeight < 0.0f ? 0.0f : e.boxHeight));
            EXPECT_EQ(a.mob, mob);
            EXPECT_EQ(a.stackable, stack);
            EXPECT_EQ(a.fallingBlock, fall);
            EXPECT_EQ(a.cushion, cush);
            EXPECT_EQ(a.type, (e.boxWidth > 0 && e.boxHeight > 0 ? std::string() : e.type));
        }
        EXPECT_EQ(n, compactActors.size());
        if (pass < 10)
            tracker.RemoveRuntime(pass + 1);
    }
}

TEST(DynamicLightSelection, MatchesTheReference) {
    std::mt19937 rng(7420);

    for (int trial = 0; trial < 1000; ++trial) {
        std::vector<dynlight::Light> original;
        for (unsigned i = 0; i < rng() % 64 + 10; ++i)
            original.push_back({glm::dvec3(int(rng() % 15) - 7, int(rng() % 15) - 7, int(rng() % 15) - 7),
                                float(rng() % 15 + 1)});
        auto changed = original;
        const glm::dvec3 camera(int(rng() % 10), 64, 0);
        const size_t limit = rng() % 40;
        std::ranges::sort(original, [&](const auto& a, const auto& b) {
            const double sa = a.level - glm::distance(a.pos, camera);
            const double sb = b.level - glm::distance(b.pos, camera);
            if (sa != sb)
                return sa > sb;
            return std::tie(a.pos.x, a.pos.y, a.pos.z) < std::tie(b.pos.x, b.pos.y, b.pos.z);
        });
        if (original.size() > limit)
            original.resize(limit);
        dynlight::Select(changed, camera, limit);
        ASSERT_EQ(original.size(), changed.size());
        for (size_t j = 0; j < original.size(); ++j) {
            EXPECT_EQ(original[j].pos, changed[j].pos);
            EXPECT_EQ(original[j].level, changed[j].level);
        }
    }
    // Equal scores at the selection boundary must not depend on input order.
    std::vector<dynlight::Light> tied{{{1, 0, 0}, 4}, {{-1, 0, 0}, 4}, {{0, 0, 1}, 4}};
    dynlight::Select(tied, {0, 0, 0}, 2);
    ASSERT_EQ(tied.size(), 2);
    EXPECT_EQ(tied[0].pos, glm::dvec3(-1, 0, 0));
    EXPECT_EQ(tied[1].pos, glm::dvec3(0, 0, 1));
}

TEST(DynamicLightSelection, BurningActorsOutshineWhatTheyHold) {
    perlin::entity::Entity player;
    player.mainHand = "minecraft:soul_torch";
    EXPECT_EQ(perlin::dynlight::ActorLevel(player), 10);
    player.SetFlag(perlin::entity::flag::Onfire);
    EXPECT_EQ(perlin::dynlight::ActorLevel(player), 15);
    player.SetFlag(perlin::entity::flag::FireImmune);
    EXPECT_EQ(perlin::dynlight::ActorLevel(player), 10);
}

TEST(DynamicLightSelection, ItemLevels) {
    EXPECT_EQ(dynlight::ItemLevel("minecraft:torch"), 14);
    EXPECT_EQ(dynlight::ItemLevel("minecraft:yellow_candle"), 3);
    EXPECT_EQ(dynlight::ItemLevel("torch"), 14);
    EXPECT_EQ(dynlight::ItemLevel("other:torch"), 0);
}
