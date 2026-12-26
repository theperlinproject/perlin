#include "perlite/LocalWorld.hpp"

#include "embed/HostConfig.hpp"
#include "network/loopback/LocalChannel.hpp"
#include "protocol/Version.hpp"
#include "server/GameData.hpp"
#include "server/Server.hpp"
#include "util/Log.hpp"
#include "util/ThreadName.hpp"
#include "world/level/levelgen/Generator.hpp"

#include <exception>
#include <utility>

namespace perlin::server {
    class LocalTransport final : public Transport {
    public:
        explicit LocalTransport(std::shared_ptr<LocalWorld> world) : world(std::move(world)) {
            info.name = "Singleplayer";
            info.version = kBedrockVersion;
        }
        ~LocalTransport() override {
            LocalTransport::Disconnect();
        }

        void Disconnect() override {
            asked = true;
            if (channel) {
                channel->Leave();
            }
        }
        bool SendReliable(const std::vector<uint8_t>&) override {
            return false;
        }
        bool SendUnreliable(const std::vector<uint8_t>&) override {
            return false;
        }
        bool TryReceive(std::vector<uint8_t>&) override {
            return false;
        }
        bool CarriesPackets() const override {
            return true;
        }
        bool SendPacket(Packet packet) override {
            return channel && channel->SendToServer(std::move(packet));
        }
        bool TryReceivePacket(Packet& out) override {
            return channel && channel->Receive(out);
        }
        void SetChunkBacklog(size_t chunks) override {
            if (channel) {
                channel->SetChunkBacklog(chunks);
            }
        }
        bool SupportsReceiveWait() const override {
            return true;
        }
        bool WaitForData(std::chrono::milliseconds limit) override {
            return channel && channel->WaitForPacket(limit);
        }
        bool IsConnected() const override {
            return channel && channel->Alive();
        }
        bool IsLocalLoopback() const override {
            return true;
        }
        bool HasLivenessTimeout() const override {
            return true;
        }
        std::string LastError() const override {
            return error;
        }
        // The session asks for this first, on its connect thread.
        const NetherNetServerInfo& Info() const override {
            if (!std::exchange(asked, true)) {
                Open();
            }
            return info;
        }

    private:
        void Open() const {
            std::unique_lock lock(world->mutex);
            world->startEnded.wait(lock, [this] {
                return world->started.has_value();
            });
            if (!*world->started) {
                error = world->started->error();
                return;
            }
            channel = world->server->Loopback().ConnectLocal();
            if (channel) {
                info.protocol = kBedrockProtocol;
            } else {
                error = "the world is closed";
            }
        }

        std::shared_ptr<LocalWorld> world; // the channel wakes its server
        mutable std::shared_ptr<LocalChannel> channel;
        mutable bool asked = false;
        mutable std::string error;
        mutable NetherNetServerInfo info;
    };

    void PrepareWorlds() {
        // The start of a world reports the error.
        if (std::string error; !LoadGameData({}, error))
            return;
        // Its noise, biome and feature tables stay for the worlds to come.
        CreateTerrainBackend({}, kOverworld);
    }

    LocalWorld::LocalWorld() = default;
    LocalWorld::~LocalWorld() = default;

    std::expected<void, std::string> LocalWorld::Start(const std::string& dataDir,
                                                       const std::string& configJson, ThreadPool& workers,
                                                       const std::function<void(StartStep)>& onStep) {
        NameThisThread("Server thread");
        const auto result = Load(dataDir, configJson, workers, onStep);
        {
            std::lock_guard lock(mutex);
            if (result && (server->config.generator == "bedrock" || server->config.generator == "vanilla"))
                terrainSeed = server->config.seed;
            started = result;
        }
        startEnded.notify_all();
        return result;
    }

    std::expected<void, std::string> LocalWorld::Load(const std::string& dataDir,
                                                      const std::string& configJson, ThreadPool& workers,
                                                      const std::function<void(StartStep)>& onStep) {
        try {
            auto config = HostConfig(dataDir, configJson, true);
            if (!config) {
                return std::unexpected(config.error());
            }
            config->workers = &workers;
            auto made = std::make_unique<Server>(std::move(*config));
            {
                std::lock_guard lock(mutex);
                server = std::move(made);
                if (leaving) {
                    server->RequestStop();
                }
            }
            std::string error;
            if (!server->Start(error, onStep)) {
                return std::unexpected(error);
            }
        } catch (const std::exception& e) {
            return std::unexpected(e.what());
        }
        return {};
    }

    void LocalWorld::Play() {
        try {
            server->Run();
        } catch (const std::exception& e) {
            LogError("perlite", "server crashed: {}", e.what());
        }
    }

    void LocalWorld::Close() {
        server->Stop();
    }

    std::optional<uint64_t> LocalWorld::TerrainSeed() {
        std::lock_guard lock(mutex);
        return leaving ? std::nullopt : terrainSeed;
    }

    void LocalWorld::Leave() {
        std::lock_guard lock(mutex);
        leaving = true;
        if (server) {
            server->RequestStop();
            server->Wake();
        }
    }

    void LocalWorld::SetPaused(bool paused) {
        std::lock_guard lock(mutex);
        if (server) {
            server->SetEmbeddedPaused(paused);
        }
    }

    std::unique_ptr<Transport> LocalWorld::Connect() {
        return std::make_unique<LocalTransport>(shared_from_this());
    }
}
