#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "util/ThreadPool.hpp"
#include "network/xbox/Featured.hpp"
#include "network/xbox/Realms.hpp"
#include "util/Log.hpp"

#include <exception>
#include <thread>
#include <utility>

namespace perlin {
    namespace {
        thread_local const bedrock::Session* transferOwner = nullptr;
        struct TransferScope {
            std::atomic<bool>& active;
            explicit TransferScope(const bedrock::Session* owner, std::atomic<bool>& active)
                : active(active) {
                transferOwner = owner;
            }
            ~TransferScope() {
                transferOwner = nullptr;
                active.store(false, std::memory_order_release);
            }
        };
    }

    bool bedrock::Session::IsTransferWorker() const {
        return transferOwner == this;
    }

    void bedrock::Session::BeginTransfer() {
        auto& connection = game.Connection();

        connection.transferRequested = false;
        if (game.Connection().Cancelled())
            return;
        if (connection.transferThread.joinable())
            connection.transferThread.join();
        connection.transferring = true;
        const std::string host = connection.transferHost;
        const uint16_t port = connection.transferPort;
        const bool reconnect = std::exchange(connection.reconnectRequested, false);
        try {
            connection.transferThread = std::thread([this, host, port, reconnect] {
                NameThisThread("perlin-transfer");
                TransferScope scope(this, game.Connection().transferring);
                try {
                    Log("bedrock", "transferring to {}:{}", host, port);
                    if (game.Connection().Cancelled())
                        return;
                    ResetForTransfer();
                    std::string destination = host;
                    uint16_t destinationPort = port;
                    auto& lease = game.Connection().friendLease;
                    if (reconnect && lease && (lease->realmId != 0 || !lease->experienceId.empty())) {
                        if (!RefreshRealm(destination, destinationPort))
                            return;
                    } else if (!reconnect && lease) {
                        // A server-issued Transfer targets a new address, not the original Realm peer.
                        lease->Release();
                        lease.reset();
                    }
                    const bool connected = ConnectWithRetry(destination, destinationPort, true, reconnect);
                    if (!connected)
                        Log("bedrock", "transfer failed: {}", game.Connection().report.Error());
                    else
                        Log("bedrock", "transfer complete");
                } catch (const std::exception& e) {
                    game.Connection().Fail(e.what());
                } catch (...) {
                    game.Connection().Fail("server transfer failed");
                }
            });
        } catch (...) {
            connection.transferring.store(false, std::memory_order_release);
            game.Connection().Fail("could not start server transfer worker");
        }
    }

    bool bedrock::Session::RefreshRealm(std::string& host, uint16_t& port) {
        auto& lease = game.Connection().friendLease;
        if (!lease || (lease->realmId == 0 && lease->experienceId.empty()))
            return true;
        const int64_t id = lease->realmId;
        const std::string experienceId = lease->experienceId;
        const std::string worldName = lease->worldName;
        if (!lease->realmRetired.exchange(true) && lease->signaling)
            lease->signaling->Close();
        std::string error;
        if (!experienceId.empty()) {
            featured::JoinAddress address;
            xbox::ServiceInfo service;
            if (!game.Connection().account ||
                !game.Connection().account->ServiceSession(kBedrockVersion, service, error) ||
                !featured::JoinExperience(service, experienceId, address, error)) {
                if (error.empty())
                    error = "Could not refresh the experience connection";
                game.Connection().report.SetDisconnect(-1, error, true);
                game.Connection().Fail(error);
                return false;
            }
            const bool signaling =
                address.protocol == "NETHERNET_JSONRPC" ||
                (address.protocol == "NETHERNET" && address.host.empty() && !address.netherNetId.empty());
            if (signaling) {
                std::shared_ptr<friendworld::Lease> fresh;
                const std::string label = !address.worldName.empty() ? address.worldName : worldName;
                if (!friendworld::JoinSignaledWorld(service, address.netherNetId, address.protocol, label,
                                                    fresh, error)) {
                    if (error.empty())
                        error = "Could not reconnect to the experience";
                    game.Connection().report.SetDisconnect(-1, error, true);
                    game.Connection().Fail(error);
                    return false;
                }
                fresh->experienceId = experienceId;
                lease = std::move(fresh);
                host = address.netherNetId;
                port = 0;
            } else {
                lease->Release();
                lease.reset();
                host = address.host;
                port = address.port;
            }
            Log("featured", "refreshed experience join endpoint for {}", experienceId);
            return true;
        }
        realms::Address address;
        std::shared_ptr<friendworld::Lease> fresh;
        if (!game.Connection().account || !realms::Join(*game.Connection().account, id, address, error) ||
            address.protocol == "DEFAULT" ||
            !friendworld::JoinRealm(*game.Connection().account, address.host, address.protocol,
                                    kBedrockVersion, worldName, fresh, error)) {
            if (error.empty())
                error = "Could not refresh the Realm connection";
            game.Connection().report.SetDisconnect(-1, error, true);
            game.Connection().Fail(error);
            return false;
        }
        fresh->realmId = id;
        lease = std::move(fresh);
        host = address.host;
        port = 0;
        Log("realms", "refreshed Realm join endpoint for {}", id);
        return true;
    }

    void bedrock::Session::ResetForTransfer() {
        auto& loading = game.Loading();
        auto& motion = game.Movement();

        StopBatchPipeline();
        game.chunkPipeline.Stop();
        game.Events().scriptMessages.Clear();
        loading.grantedRadius = 0;
        loading.viewRadiusChunks = 0;
        Disconnect();
        game.ResetWorldForDimension();
        game.chunkPipeline.Start();
        game.Entities().Clear();
        ResetNegotiation();
        game.World().SetEmbeddedPaused(false);
        loading.ResetSpawn();
        loading.initializedSent = false;
        loading.gotSpawn = false;
        motion.runtimeId = 0;
        motion.uniqueId = 0;
        game.ResetPlayerState();
        motion.pose = session::PlayerPose{};
        motion.haveLastAuthPos = false;
        loading.haveStartPos = false;
        game.Movement().ResetProtocol();
        game.Loading().ResetPlacement();
        game.World().dimAckPending = false;
        game.Stats().diagLostLogged = false;
        loading.chunksReceived = 0;
        game.Connection().stage = session::ConnectionStage::Connecting;
        game.Observers().RecordTransfer();
    }
}
