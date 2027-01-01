#include "server/level/Dimensions.hpp"

#include "util/Log.hpp"
#include "network/Connection.hpp"
#include "network/session/Session.hpp"
#include "server/Config.hpp"
#include "server/player/PlayerList.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/levelgen/Generator.hpp"
#include "world/level/storage/WorldStorage.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::server {
    namespace {
        ChunkPos ChunkUnder(const Session& player, double scale = 1.0) {
            return {static_cast<int>(std::floor(player.X() * scale)) >> 4,
                    static_cast<int>(std::floor(player.Z() * scale)) >> 4};
        }
    }

    Dimensions::Dimensions(const ServerConfig& config, ThreadPool& workers, EventQueue& finished)
        : config(config), workers(workers), finished(finished) {}
    Dimensions::~Dimensions() = default;

    void Dimensions::Open(int dimension, std::unique_ptr<TerrainBackend> terrain) {
        auto& world = worlds[static_cast<size_t>(dimension)];
        world = std::make_unique<ChunkManager>(std::move(terrain), workers, config.maxThreads, dimension);
        world->OnFinished([this] {
            finished.Wake();
        });
        world->SetStore(store);
    }

    void Dimensions::SetStore(ChunkStore* next) {
        store = next;
        for (auto& world : worlds)
            if (world)
                world->SetStore(store);
    }

    void Dimensions::StopWork() {
        for (auto& world : worlds)
            if (world)
                world->StopWork();
    }

    void Dimensions::Close() {
        for (auto& world : worlds)
            world.reset();
    }

    ChunkManager* Dimensions::Loaded(int dimension) const {
        if (dimension < 0 || dimension >= kDimensionCount)
            return nullptr;
        return worlds[static_cast<size_t>(dimension)].get();
    }

    ChunkManager& Dimensions::World(int dimension) {
        if (ChunkManager* running = Loaded(dimension))
            return *running;
        if (dimension != kNether && dimension != kEnd)
            return *worlds[kOverworld];
        std::unique_ptr<TerrainBackend> terrain = CreateTerrainBackend(config, dimension);
        Log("perlite", "Terrain generator: {}", terrain->Name());
        Open(dimension, std::move(terrain));
        return *worlds[static_cast<size_t>(dimension)];
    }

    bool Dimensions::Beta() const {
        return config.Beta();
    }

    bool Dimensions::Valid(int dimension) const {
        if (dimension == kEnd && !config.Rules().endDimension)
            return false;
        return (dimension >= kOverworld && dimension <= kEnd) || (dimension == kCustom && Loaded(dimension));
    }

    uint16_t Dimensions::BlockAt(const BlockPos& at) {
        const ChunkColumn* column = World(at.dimension).Column(at.x >> 4, at.z >> 4);
        return column ? column->Get(at.x & 15, at.y, at.z & 15) : BlockRegistry::kAir;
    }

    void Dimensions::Pump() {
        for (auto& world : worlds)
            if (world)
                world->Pump();
    }

    void Dimensions::SetViewers(const PlayerList& players) {
        for (int dimension = 0; dimension < kDimensionCount; dimension++) {
            ChunkManager* world = Loaded(dimension);
            if (!world)
                continue;
            std::vector<ChunkManager::Viewer> viewers;
            for (const Session* s : players.Connected())
                if (s->DimensionId() == dimension && s->ChunkRadius() > 0)
                    viewers.push_back({ChunkUnder(*s), s->ChunkRadius(), s->ChunkFlightLead()});
            world->SetViewers(std::move(viewers));
        }
    }

    void Dimensions::UnloadFar(const PlayerList& players, std::span<const std::array<int, 3>> endAnchors) {
        constexpr int kMargin = 4;
        for (int dimension = 0; dimension < kDimensionCount; dimension++) {
            ChunkManager* world = Loaded(dimension);
            if (!world || world->Loaded() == 0)
                continue;
            std::vector<ChunkManager::Viewer> viewers;
            for (const Session* s : players.Connected())
                if (s->DimensionId() == dimension)
                    viewers.push_back({ChunkUnder(*s), std::max(s->ChunkRadius(), 8)});
                else if (s->portalTicks > 0 && (dimension == kNether || s->DimensionId() == kNether))
                    // Keep what a player standing in a nether portal is about to travel to.
                    viewers.push_back({ChunkUnder(*s, dimension == kNether ? 1.0 / 8.0 : 8.0), 2});
            if (dimension == kEnd && !viewers.empty())
                for (const auto& [x, z, radius] : endAnchors)
                    viewers.push_back({{x, z}, radius});
            if (!viewers.empty())
                world->UnloadFar(viewers, kMargin);
        }
    }

    size_t Dimensions::SaveDirty() {
        size_t saved = 0;
        for (auto& world : worlds)
            if (world)
                saved += world->SaveDirty();
        return saved;
    }

    size_t Dimensions::LoadedChunks() const {
        size_t count = 0;
        for (const auto& world : worlds)
            if (world)
                count += world->Loaded();
        return count;
    }
}
