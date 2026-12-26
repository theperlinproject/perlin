#include "client/features/singleplayer/EmbeddedServer.hpp"

#include "client/systems/i18n/Lang.hpp"
#include "perlite/LocalWorld.hpp"
#include "util/Json.hpp"
#include "util/Log.hpp"
#include "util/ThreadPool.hpp"
#include "world/level/block/BlockData.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace perlin {
    using server::StartStep;

    namespace {
        std::string StepText(StartStep step) {
            switch (step) {
            case StartStep::OpenWorld:
                return i18n::TrOr("perlin.loading.openWorld", "Opening the world");
            case StartStep::LoadData:
                return i18n::TrOr("perlin.loading.gameData", "Loading blocks and items");
            case StartStep::PrepareTerrain:
                return i18n::TrOr("perlin.loading.terrain", "Preparing the terrain");
            case StartStep::LoadMods:
                return i18n::TrOr("perlin.loading.mods", "Loading mods");
            case StartStep::Ready:
                break;
            }
            return {};
        }

        const char* StepName(StartStep step) {
            switch (step) {
            case StartStep::OpenWorld:
                return "opens the world";
            case StartStep::LoadData:
                return "loads blocks and items";
            case StartStep::PrepareTerrain:
                return "prepares the terrain";
            case StartStep::LoadMods:
                return "loads mods";
            case StartStep::Ready:
                break;
            }
            return "is ready";
        }
    }

    struct EmbeddedServer::World {
        enum class Phase { Starting, Playing, Saving, Closed };

        explicit World(ThreadPool& workers) : workers(workers) {}

        ThreadPool& workers;
        std::string dataDir, config, folder;
        bool hasMods = false;
        std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
        std::shared_ptr<server::LocalWorld> local = std::make_shared<server::LocalWorld>();
        bool paused = false;

        // The world's thread writes these. The render thread and later worlds read them.
        mutable std::mutex mutex;
        std::condition_variable changed;
        Phase phase = Phase::Starting;
        StartStep step = StartStep::OpenWorld;

        std::thread thread;

        void Enter(Phase next) {
            {
                std::lock_guard lock(mutex);
                phase = next;
            }
            changed.notify_all();
        }
        void WaitFor(Phase wanted) {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] {
                return phase >= wanted;
            });
        }
        Phase Now() const {
            std::lock_guard lock(mutex);
            return phase;
        }
        void Trace(const char* what) const {
            const auto elapsed = std::chrono::steady_clock::now() - began;
            Log("startup", "Singleplayer server {} after {} ms", what,
                std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
        }

        // Mods change data that all worlds share, and a world's files have one owner.
        bool MustWaitForSaveOf(const World& earlier) const {
            return hasMods || earlier.hasMods || folder == earlier.folder;
        }

        void Live(std::vector<std::shared_ptr<World>> earlier, const std::shared_future<void>& prepared) {
            for (const auto& world : earlier) {
                world->WaitFor(MustWaitForSaveOf(*world) ? Phase::Closed : Phase::Saving);
            }
            earlier.clear();
            if (hasMods && prepared.valid()) {
                prepared.wait();
            }
            LoadBlockData();
            const auto started = local->Start(dataDir, config, workers, [this](StartStep next) {
                Trace(StepName(next));
                std::lock_guard lock(mutex);
                step = next;
            });
            if (!started) {
                Log("singleplayer", "{}", started.error());
                Enter(Phase::Closed);
                return;
            }
            Enter(Phase::Playing);
            local->Play();
            Enter(Phase::Saving);
            local->Close();
            Enter(Phase::Closed);
        }
    };

    EmbeddedServer::~EmbeddedServer() {
        Stop();
        for (const auto& world : leaving) {
            world->thread.join();
        }
    }

    void EmbeddedServer::Prepare(ThreadPool& workers) {
        if (prepared.valid()) {
            return;
        }
        const auto task = std::make_shared<std::packaged_task<void()>>([] {
            LoadBlockData();
            server::PrepareWorlds();
        });
        // A full pool is no loss: the world loads the data itself.
        if (workers.TrySubmit([task] {
                (*task)();
            })) {
            prepared = task->get_future().share();
        }
    }

    void EmbeddedServer::ForgetClosedWorlds() {
        std::erase_if(leaving, [](const auto& world) {
            if (world->Now() != World::Phase::Closed) {
                return false;
            }
            world->thread.join();
            return true;
        });
    }

    void EmbeddedServer::StartAsync(const std::string& dataDir, const std::string& configJson,
                                    ThreadPool& workers) {
        Stop();
        ForgetClosedWorlds();
        current = std::make_shared<World>(workers);
        current->dataDir = dataDir;
        current->config = configJson;
        if (const auto config = json::Document::Parse(configJson)) {
            const json::View root = config->root();
            current->folder = dataDir + "/" + root["world_folder"].str();
            current->hasMods = !root["host_plugins"].empty();
        }
        current->thread =
            std::thread([world = current.get(), earlier = leaving, prepared = prepared]() mutable {
                world->Live(std::move(earlier), prepared);
            });
    }

    void EmbeddedServer::Stop() {
        if (!current) {
            return;
        }
        current->local->Leave();
        leaving.push_back(std::move(current));
    }

    EmbeddedServer::SetupStatus EmbeddedServer::Status() const {
        if (!current) {
            return {};
        }
        std::lock_guard lock(current->mutex);
        if (current->phase != World::Phase::Starting) {
            return {};
        }
        return {.starting = true,
                .text = StepText(current->step),
                .progress = static_cast<float>(current->step) / static_cast<float>(StartStep::Ready)};
    }

    std::optional<uint64_t> EmbeddedServer::TerrainSeed() const {
        return current ? current->local->TerrainSeed() : std::nullopt;
    }

    bool EmbeddedServer::Running() const {
        return current && current->Now() <= World::Phase::Playing;
    }

    bool EmbeddedServer::SetPaused(bool paused) {
        if (!current || current->Now() != World::Phase::Playing) {
            return false;
        }
        if (std::exchange(current->paused, paused) != paused) {
            current->local->SetPaused(paused);
        }
        return true;
    }

    std::unique_ptr<Transport> EmbeddedServer::Connect() {
        return current ? current->local->Connect() : nullptr;
    }
}
