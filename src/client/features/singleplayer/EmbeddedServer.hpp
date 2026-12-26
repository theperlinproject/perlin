#pragma once

#include "network/Transport.hpp"

#include <future>
#include <optional>
#include <memory>
#include <string>
#include <vector>

namespace perlin {
    class ThreadPool;

    // Runs singleplayer worlds. Each world has one thread, which starts it, plays it and saves it.
    // The terrain is generated on the caller's pool.
    class EmbeddedServer {
    public:
        EmbeddedServer() = default;
        ~EmbeddedServer();
        EmbeddedServer(const EmbeddedServer&) = delete;
        EmbeddedServer& operator=(const EmbeddedServer&) = delete;

        struct SetupStatus {
            bool starting = false;
            std::string text;
            float progress = -1.0f;
        };

        // Loads in the background what every world needs, for the first world to start sooner.
        void Prepare(ThreadPool& workers);
        // Connect() can be called right away: its transport waits for the world.
        void StartAsync(const std::string& dataDir, const std::string& configJson, ThreadPool& workers);
        // Returns at once. The world saves itself in the background.
        void Stop();
        bool SetPaused(bool paused);
        bool Running() const;
        std::optional<uint64_t> TerrainSeed() const;
        SetupStatus Status() const;
        std::unique_ptr<Transport> Connect();

    private:
        struct World;
        void ForgetClosedWorlds();

        std::shared_future<void> prepared;
        std::shared_ptr<World> current;
        std::vector<std::shared_ptr<World>> leaving;
    };
}
