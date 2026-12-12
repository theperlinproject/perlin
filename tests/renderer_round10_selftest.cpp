#include "client/systems/renderer/gpu/ChunkChangeSet.hpp"
#include "client/systems/renderer/gpu/SkinWorkPolicy.hpp"
#include "client/systems/renderer/gpu/TerrainRecordSummary.hpp"

#include <array>
#include <cstdio>
#include <numeric>
#include <random>
#include <unordered_set>

using namespace perlin::gpu;

namespace {
    using Faces = std::array<uint32_t, 7>;

    // Reference: contiguous visible faces form a run; nonempty hidden faces
    // close it. Native indexed rendering subdivides each run at 16383 quads.
    uint32_t Commands(const Faces& faces, uint32_t mask, bool local) {
        uint32_t commands = 0, run = 0;
        const auto flush = [&] {
            if (run)
                commands += local ? LocalRunCount(run) : 1u;
            run = 0;
        };
        for (uint32_t i = 0; i < faces.size(); ++i) {
            if (mask & (1u << i))
                run += faces[i];
            else if (faces[i])
                flush();
        }
        flush();
        return commands;
    }

    bool CheckBound(const Faces& faces, uint32_t mask) {
        const uint32_t total = std::accumulate(faces.begin(), faces.end(), 0u);
        const uint32_t groups =
            static_cast<uint32_t>(std::count_if(faces.begin(), faces.end(), [](uint32_t n) {
                return n != 0;
            }));
        const uint32_t bound = TerrainRecordCommandBound(TerrainRecordFlags(false, faces), faces);
        const uint32_t legacy = TerrainRecordCommandBound(1, faces);
        const uint32_t old = LocalRunBound(total, std::min(groups, 4u));
        return bound == legacy && bound <= old && bound >= LocalRunCount(total) &&
               bound >= Commands(faces, mask, true) && bound >= Commands(faces, mask, false);
    }

    struct Key {
        int64_t value;
        bool lod;
        bool operator==(const Key&) const = default;
    };
    struct Hash {
        size_t operator()(const Key& key) const {
            return std::hash<int64_t>{}(key.value) ^ (key.lod ? 0x9e3779b97f4a7c15ull : 0ull);
        }
    };
}

int main() {
    std::mt19937_64 random(12378);
    uint64_t oldBound = 0, newBound = 0;
    size_t terrainChecks = 0;
    for (uint32_t occupied = 0; occupied < 128; ++occupied) {
        Faces faces{};
        for (uint32_t i = 0; i < faces.size(); ++i)
            if (occupied & (1u << i))
                faces[i] = 6 * (i + 1);
        const auto groups = static_cast<uint32_t>(std::popcount(occupied));
        oldBound += LocalRunBound(std::accumulate(faces.begin(), faces.end(), 0u), std::min(groups, 4u));
        newBound += TerrainRecordCommandBound(TerrainRecordFlags(false, faces), faces);
        for (uint32_t mask = 0; mask < 128; ++mask) {
            if (!CheckBound(faces, mask))
                return 1;
            ++terrainChecks;
        }
    }
    for (size_t i = 0; i < 200000; ++i) {
        Faces faces{};
        for (auto& face : faces)
            if (random() % 3)
                face = 6 * static_cast<uint32_t>(random() % (i % 7 ? 30000 : 2000000));
        if (!CheckBound(faces, static_cast<uint32_t>(random() % 128)))
            return 2;
        ++terrainChecks;
    }
    std::printf("%zu terrain command bounds; exhaustive mask reservations %llu -> %llu\n", terrainChecks,
                static_cast<unsigned long long>(oldBound), static_cast<unsigned long long>(newBound));

    ChunkChangeSet changes;
    std::unordered_set<Key, Hash> reference;
    size_t chunkChecks = 0;
    for (size_t frame = 0; frame < 400; ++frame) {
        const size_t n = random() % 4097;
        changes.Reset(n);
        reference.clear();
        reference.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            const int64_t key = static_cast<int64_t>(random() % 4000) - 2000;
            const bool lod = random() % 2 != 0;
            if (changes.Insert(key, lod) != reference.insert({key, lod}).second)
                return 3;
            ++chunkChecks;
        }
    }
    std::printf("%zu exact chunk insertion/order checks\n", chunkChecks);

    std::vector<SkinBatchInput> jobs;
    std::vector<uint32_t> order, expected;
    for (size_t frame = 0; frame < 2000; ++frame) {
        jobs.resize(random() % 512);
        for (auto& job : jobs)
            job = {static_cast<uint32_t>(random() % 9), static_cast<uint32_t>(random() % 3),
                   static_cast<uint32_t>(random() % 5), (random() % 50) * 16, 16};
        const auto key = [](const SkinBatchInput& x) {
            return std::tie(x.skin, x.bones, x.count, x.offset);
        };
        if (frame % 2 == 0)
            std::stable_sort(jobs.begin(), jobs.end(), [&](const auto& a, const auto& b) {
                return key(a) < key(b);
            });
        expected.resize(jobs.size());
        std::iota(expected.begin(), expected.end(), 0u);
        std::stable_sort(expected.begin(), expected.end(), [&](uint32_t a, uint32_t b) {
            return key(jobs[a]) < key(jobs[b]);
        });
        OrderSkinBatches(jobs, order);
        if (order != expected)
            return 4;
    }
    std::puts("2000 skin batch order comparisons passed");
}
