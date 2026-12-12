#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/model/EntityTracker.hpp"
#include "client/systems/renderer/DynamicLights.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <iostream>
#include <random>
#include <tuple>
using namespace perlin;
int main() {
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
            assert(n < compactActors.size());
            const auto& a = compactActors[n++];
            assert(a.runtimeId == e.runtimeId && a.uniqueId == e.uniqueId && a.pos == e.pos);
            assert(a.boxWidth == (e.boxWidth < 0.0f ? 0.0f : e.boxWidth));
            assert(a.boxHeight == (e.boxHeight < 0.0f ? 0.0f : e.boxHeight));
            assert(a.mob == mob && a.stackable == stack && a.fallingBlock == fall && a.cushion == cush);
            assert(a.type == (e.boxWidth > 0 && e.boxHeight > 0 ? std::string() : e.type));
        }
        assert(n == compactActors.size());
        if (pass < 10)
            tracker.RemoveRuntime(pass + 1);
    }
    auto time = [&](auto&& f) {
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 200; ++i)
            f();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    std::cout << "Snapshot 200 iterations: full " << time([&] {
        tracker.Snapshot(full);
    }) << " ms; compact "
              << time([&] {
                     tracker.SnapshotCollision(compactActors);
                 })
              << " ms\n";
    std::cout << "Snapshot elements: " << full.size() << " full, " << compactActors.size()
              << " compact; sizeof: " << sizeof(entity::Entity) << " / " << sizeof(entity::CollisionActor)
              << " bytes\n";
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
        assert(original.size() == changed.size());
        for (size_t j = 0; j < original.size(); ++j)
            assert(original[j].pos == changed[j].pos && original[j].level == changed[j].level);
    }
    // Equal scores at the selection boundary must not depend on input order.
    std::vector<dynlight::Light> tied{{{1, 0, 0}, 4}, {{-1, 0, 0}, 4}, {{0, 0, 1}, 4}};
    dynlight::Select(tied, {0, 0, 0}, 2);
    assert(tied.size() == 2 && tied[0].pos == glm::dvec3(-1, 0, 0) && tied[1].pos == glm::dvec3(0, 0, 1));
    assert(dynlight::ItemLevel("minecraft:torch") == 14);
    assert(dynlight::ItemLevel("minecraft:yellow_candle") == 3);
    assert(dynlight::ItemLevel("torch") == 14);
    assert(dynlight::ItemLevel("other:torch") == 0);
    std::cout << "Collision snapshot and 1000 dynamic-light selection comparisons passed\n";
}
