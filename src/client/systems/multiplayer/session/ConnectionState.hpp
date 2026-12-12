#pragma once
#include "client/systems/multiplayer/session/Views.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "client/systems/multiplayer/PackDownloader.hpp"
#include "network/FriendWorld.hpp"
#include "network/XboxAuth.hpp"
#include <atomic>
#include <future>
#include <mutex>
#include <memory>
#include <string>
#include <thread>

struct ec_key_st;

namespace perlin::session {
    struct ConnectionState {
        session::OutdatedSide loginRejection = session::OutdatedSide::None;

        PackDownloader packs;
        std::future<std::pair<bool, std::string>> authTask;
        size_t packsExpected = 0;
        std::atomic<bool> cancelled{false};
        std::atomic<bool> transferring{false};
        std::atomic<bool> transferRequested{false};
        std::thread transferThread;

        std::mutex updateMutex;
        std::string transferHost;
        uint16_t transferPort = 0;
        std::string lastHost;
        uint16_t lastPort = 0;
        mutable std::mutex disconnectMutex;
        DisconnectInfo disconnectInfo;

        std::shared_ptr<friendworld::Lease> friendLease;
        xbox::Credentials onlineCreds;
        std::string accountKey;
        std::shared_ptr<::ec_key_st> swapKey;
        std::string playerUuid;
        std::string serverAddress;
        std::string gameVersion;
        int protocolOverride = 0;
        std::atomic<bool> joinOlderServers{true};
        std::string versionOverride;

        std::atomic<int> serverProtocol{0};
        std::atomic<int32_t> shieldItemId{-1};
    };
}
