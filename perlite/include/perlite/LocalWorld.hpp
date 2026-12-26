#pragma once
#include "network/Transport.hpp"
#include "perlite/StartStep.hpp"

#include <condition_variable>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace perlin {
    class ThreadPool;
}

namespace perlin::server {
    class Server;

    // Loads what every world needs, so that the first one starts as fast as the next.
    void PrepareWorlds();

    // A world that a client plays in its own process. One thread calls Start, Play and Close, in that
    // order. Any thread may call the rest.
    class LocalWorld : public std::enable_shared_from_this<LocalWorld> {
    public:
        LocalWorld();
        ~LocalWorld();
        LocalWorld(const LocalWorld&) = delete;
        LocalWorld& operator=(const LocalWorld&) = delete;

        // The world generates its terrain on workers, which must outlive Close.
        std::expected<void, std::string> Start(const std::string& dataDir, const std::string& configJson,
                                               ThreadPool& workers,
                                               const std::function<void(StartStep)>& onStep);
        // Returns after Leave.
        void Play();
        // Saves the world.
        void Close();

        // The resolved seed of a vanilla overworld, after storage has loaded.
        std::optional<uint64_t> TerrainSeed();
        void Leave();
        void SetPaused(bool paused);
        // The transport's Info() waits for the end of Start.
        std::unique_ptr<Transport> Connect();

    private:
        friend class LocalTransport;
        std::expected<void, std::string> Load(const std::string& dataDir, const std::string& configJson,
                                              ThreadPool& workers,
                                              const std::function<void(StartStep)>& onStep);

        // Between the world's thread, which makes the server, and the threads that join or leave.
        std::mutex mutex;
        std::condition_variable startEnded;
        std::unique_ptr<Server> server;
        std::optional<std::expected<void, std::string>> started;
        std::optional<uint64_t> terrainSeed;
        bool leaving = false;
    };
}
