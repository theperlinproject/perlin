// Worker count must not change generated terrain or the features placed across chunk borders.
#include "server/Config.hpp"
#include "perlite/TerrainPreview.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"
#include "util/ThreadPool.hpp"
#include "world/level/chunk/ChunkManager.hpp"
#include "world/level/end/EndGen.hpp"
#include "world/level/levelgen/Generator.hpp"

#include <chrono>
#include <cstdio>
#include <map>
#include <string>
#include <thread>

using namespace perlin::server;
using perlin::BlockRegistry;

#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                          \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)

namespace {
    void Load(ChunkManager& chunks, int x0, int z0, int x1, int z1) {
        for (;;) {
            int missing = 0;
            for (int x = x0; x <= x1; x++)
                for (int z = z0; z <= z1; z++)
                    missing += chunks.Get({x, z}) == nullptr;
            chunks.Pump();
            if (!missing)
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : "resources";
    std::string error;
    if (!BlockCatalog::Instance().Load(dir, error)) {
        std::printf("block data: %s\n", error.c_str());
        return 1;
    }
    ServerConfig config;
    config.seed = 12345;
    {
        const TerrainPreview first(config.seed), same(config.seed), other(config.seed + 1);
        bool different = false;
        for (int x = -2048; x <= 2048; x += 64) {
            const auto a = first.At(x, -x, 4);
            const auto b = same.At(x, -x, 4);
            const auto c = other.At(x, -x, 4);
            CHECK(a.height >= 63 && a.height < 320);
            CHECK(a.material == b.material && a.height == b.height && a.biome == b.biome);
            CHECK(a.biome >= 0 && a.biome < TerrainPreview::BiomeCount());
            CHECK(TerrainPreview::BiomeName(a.biome)[0]);
            different |= a.height != c.height || a.material != c.material;
        }
        CHECK(different);
    }
    for (const int dimension : {kOverworld, kNether, kEnd}) {
        perlin::ThreadPool workers(4);
        ChunkManager serial(CreateTerrainBackend(config, dimension), workers, 1, dimension);
        ChunkManager parallel(CreateTerrainBackend(config, dimension), workers, 4, dimension);
        CHECK(parallel.Backend().ThreadSafe());
        Load(serial, -2, -2, 1, 1);
        Load(parallel, -2, -2, 1, 1);
        for (int x = -2; x <= 1; ++x)
            for (int z = -2; z <= 1; ++z) {
                const perlin::ChunkPos pos{x, z};
                CHECK(serial.Payload(*serial.Peek(pos), pos) == parallel.Payload(*parallel.Peek(pos), pos));
            }
    }
    {
        ServerConfig mountain = config;
        mountain.seed = 7550333081580102656ULL;
        perlin::ThreadPool workers(4);
        ChunkManager serial(CreateTerrainBackend(mountain, kOverworld), workers, 4, kOverworld);
        constexpr int cx = -88, cz = 103;
        Load(serial, cx - 2, cz - 2, cx + 1, cz + 1);
        // Compare against blocks generated independently by the full backend,
        // including negative coordinates and both sides of chunk boundaries.
        const TerrainPreview preview(mountain.seed);
        int checked = 0, matched = 0, highest = 0, lowest = 320;
        for (int z = cz * 16 - 32; z < cz * 16 + 32; z += 3)
            for (int x = cx * 16 - 32; x < cx * 16 + 32; x += 3) {
                const auto sample = preview.At(x, z, 2);
                if (sample.material == TerrainPreview::Material::Leaves ||
                    sample.material == TerrainPreview::Material::Spruce)
                    continue;
                const auto& blocks = BlockRegistry::Instance();
                int y = 319;
                while (y > 0 && blocks.Name(serial.GetBlock(x, y, z)) == "minecraft:air")
                    --y;
                ++checked;
                highest = std::max(highest, y);
                lowest = std::min(lowest, y);
                matched += std::abs(y + 1 - sample.height) <= 1;
            }
        std::printf("preview: %d of %d surface heights within one block\n", matched, checked);
        std::printf("altitude %d to %d\n", lowest, highest);
        CHECK(highest > 180 && highest - lowest > 10);
        CHECK(checked > 0 && matched * 10 >= checked * 9);
    }
    BlockRegistry& reg = BlockRegistry::Instance();
    {
        auto backend = CreateTerrainBackend(config, kEnd);
        CHECK(backend);
        perlin::ThreadPool pool(perlin::HardwareThreads());
        ChunkManager chunks(std::move(backend), pool, 0, kEnd);
        Load(chunks, -4, -4, 3, 3);
        const auto spikes = theend::Spikes(config.seed);
        CHECK(spikes.size() == 10);
        int guarded = 0;
        for (const auto& s : spikes) {
            const int cx = s.x >> 4, cz = s.z >> 4;
            Load(chunks, cx - 1, cz - 1, cx + 1, cz + 1);
            CHECK(reg.Name(chunks.GetBlock(s.x, s.height - 1, s.z)) == "minecraft:obsidian");
            CHECK(reg.Name(chunks.GetBlock(s.x, s.height, s.z)) == "minecraft:bedrock");
            CHECK(reg.Name(chunks.GetBlock(s.x + s.radius, s.height - 2, s.z)) == "minecraft:obsidian");
            guarded += s.guarded;
            if (s.guarded)
                CHECK(reg.Name(chunks.GetBlock(s.x + 2, s.height + 1, s.z)) == "minecraft:iron_bars");
        }
        CHECK(guarded == 2);
        std::printf("end: 10 pillars, %d caged\n", guarded);
    }
    {
        auto backend = CreateTerrainBackend(config, kNether);
        CHECK(backend);
        perlin::ThreadPool pool(perlin::HardwareThreads());
        ChunkManager chunks(std::move(backend), pool, 0, kNether);
        Load(chunks, -3, -3, 2, 2);
        std::map<std::string, int> count;
        for (int x = -32; x < 32; x++)
            for (int z = -32; z < 32; z++)
                for (int y = 1; y < 127; y++)
                    count[reg.Name(chunks.GetBlock(x, y, z))]++;
        for (const char* name : {"minecraft:quartz_ore", "minecraft:nether_gold_ore", "minecraft:glowstone",
                                 "minecraft:magma"}) {
            std::printf("nether: %s %d\n", name, count[name]);
            CHECK(count[name] > 0);
        }
    }
    std::printf("vanilla_dimension_test: ok\n");
    return 0;
}
