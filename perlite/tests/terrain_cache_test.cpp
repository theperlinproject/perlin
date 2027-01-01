#include "util/ThreadPool.hpp"
#include "world/level/chunk/ChunkManager.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/storage/WorldStorage.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>

using namespace perlin::server;
using perlin::BlockRegistry;
using perlin::ChunkPos;
using perlin::kMinY;
using perlin::kHeight;
using perlin::kSections;
using perlin::kCells;

namespace {
    void Check(bool ok, int line) {
        if (!ok) {
            std::fprintf(stderr, "terrain cache check failed at %d\n", line);
            std::abort();
        }
    }
#define CHECK(condition) Check((condition), __LINE__)

    std::vector<uint8_t> Reference(const ChunkColumn& column) {
        std::vector<uint8_t> result;
        std::array<bool, 256> seen{};
        for (int y = kMinY + kHeight - 1; y >= kMinY; --y)
            for (int x = 0; x < 16; ++x)
                for (int z = 0; z < 16; ++z) {
                    const auto id = column.BlockNetBiome(x, y, z);
                    if (!std::exchange(seen[id], true))
                        result.push_back(id);
                }
        return result;
    }

    void RoundTrip() {
        ChunkColumn src;
        CHECK(src.DecorationBiomes() == Reference(src));
        std::array<uint16_t, kCells> blocks{};
        std::array<uint8_t, kCells> biomes{};
        for (int s = 0; s < kSections; ++s) {
            for (int i = 0; i < kCells; ++i) {
                blocks[i] = static_cast<uint16_t>((s % 2 ? i : i / 200) + s);
                biomes[i] = static_cast<uint8_t>(s % 2 ? i / 300 : i);
            }
            src.SetSection(s, blocks.data());
            if (s % 3 == 0)
                for (int i = 0; i < 16; ++i)
                    src.SetLiquid(i, kMinY + s * 16 + i, 15 - i, static_cast<uint16_t>(i * 300 + s));
            if (s % 4 == 0)
                src.FillBlockBiomes(s, 45);
            else if (s % 4 != 3)
                src.SetBlockBiomes(s, biomes.data());
        }
        src.generatedNow = true;
        src.generated.push_back({GeneratedExtra::Loot, 4, 8, -2, "test"});
        src.version = 97;
        ChunkColumn packed = src.Clone();
        packed.Pack();
        CHECK(packed.Bytes() < src.Bytes());
        auto copy = packed.Clone();
        CHECK(!copy.generatedNow && copy.version == 97 && copy.generated.size() == 1 &&
              copy.generated[0].text == "test");
        CHECK(copy.DecorationBiomes() == Reference(src));
        for (int y = kMinY; y < kMinY + kHeight; ++y)
            for (int x = 0; x < 16; ++x)
                for (int z = 0; z < 16; ++z) {
                    CHECK(copy.Get(x, y, z) == src.Get(x, y, z));
                    CHECK(copy.GetLiquid(x, y, z) == src.GetLiquid(x, y, z));
                    CHECK(copy.BlockNetBiome(x, y, z) == src.BlockNetBiome(x, y, z));
                }
        copy.Set(0, 0, 0, 999);
        copy.SetLiquid(0, kMinY, 15, BlockRegistry::kAir);
        CHECK(copy.Get(0, 0, 0) == 999 && packed.Get(0, 0, 0) == src.Get(0, 0, 0));
        CHECK(packed.GetLiquid(1, kMinY + 49, 14) == src.GetLiquid(1, kMinY + 49, 14));
    }

    struct Backend final : TerrainBackend {
        std::atomic<int> generated{0};
        const char* Name() const override {
            return "fixture";
        }
        bool ThreadSafe() const override {
            return true;
        }
        bool Decorates() const override {
            return true;
        }
        size_t PreferredBatch() const override {
            return 4;
        }
        void Generate(std::span<const ChunkPos> positions, std::span<ChunkColumn> out) override {
            for (size_t i = 0; i < positions.size(); ++i) {
                ++generated;
                out[i].SetBiome(0, 0, static_cast<uint8_t>(positions[i].x),
                                static_cast<uint8_t>(positions[i].z));
            }
        }
        void Decorate(ChunkPos pos, const ChunkColumn* const region[], ChunkColumn&) const override {
            for (int dz = -kDecorationReach; dz <= kDecorationReach; ++dz)
                for (int dx = -kDecorationReach; dx <= kDecorationReach; ++dx) {
                    auto* c = region[DecorationSlot(dx, dz)];
                    CHECK(c && c->GenBiome(0, 0) == static_cast<uint8_t>(pos.x + dx) &&
                          c->NetBiome(0, 0) == static_cast<uint8_t>(pos.z + dz));
                }
        }
    };

    struct SlowStore final : ChunkStore {
        std::atomic<int> started{0}, finished{0};
        bool LoadChunk(int, ChunkPos, ChunkColumn&) override {
            ++started;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            ++finished;
            return true;
        }
        void SaveChunk(int, ChunkPos, const ChunkColumn&) override {}
    };

    // The saved world closes after this, so no worker may still read it.
    void StopsReading() {
        SlowStore store;
        perlin::ThreadPool pool(4);
        ChunkManager world(std::make_unique<Backend>(), pool);
        world.SetStore(&store);
        world.SetViewers({{{0, 0}, 128, {}}});
        for (int x = -10; x <= 10; ++x)
            world.Get({x, 0});
        while (store.started == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        world.StopWork();
        CHECK(store.started == store.finished);
        const int read = store.started;
        world.Get({0, 5});
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(store.started == read);
    }
}

int main() {
    RoundTrip();
    StopsReading();
    auto backend = std::make_unique<Backend>();
    const auto& count = backend->generated;
    perlin::ThreadPool pool(4);
    ChunkManager world(std::move(backend), pool);
    world.SetViewers({{{0, 0}, 128, {}}});
    for (int z = -10; z <= 10; ++z)
        for (int x = -10; x <= 10; ++x)
            world.Get({x, z});
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (world.Loaded() < 441 && std::chrono::steady_clock::now() < deadline) {
        world.Pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(world.Loaded() == 441);
    CHECK(count == 625);
    world.SetViewers({});
}
