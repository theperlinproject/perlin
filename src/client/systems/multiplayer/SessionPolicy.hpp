#pragma once
#include "network/NetherNetJoin.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace perlin::session {

    enum class BatchCompression : uint8_t { Zlib = 0x00, Snappy = 0x01, None = 0xFF };

    BatchCompression SelectBatchCompression(uint16_t algorithm, uint16_t threshold, size_t size);

    struct LoginProtocolSelection {
        enum class Source { Transport, Override, Advertisement, Transfer, CurrentRetry };
        int protocol = 0;
        Source source = Source::Transport;
    };

    LoginProtocolSelection SelectLoginProtocol(int transportProtocol, int advertisedProtocol,
                                               int previousProtocol, bool transfer, int overrideProtocol = 0,
                                               bool retryCurrent = false);

    bool IsInformativeAdvertisement(int protocol, std::string_view version);

    enum class PlayStatusKind { LoginSuccess, FailedClient, FailedSpawn, PlayerSpawn, Other };

    enum class Phase { WaitingNetworkSettings, WaitingPlayStatus, InGame, Other };

    enum class OutdatedSide { None, Client, Server };

    std::optional<nethernet::JoinPreference> SelectLoginRetry(const NetherNetServerInfo& attempt,
                                                              int overrideProtocol, OutdatedSide rejection,
                                                              bool joinOlderServers);

    struct PlayStatusDecision {
        enum class Action { Ignore, Fail, SendCacheStatus, EnterGame };

        Action action = Action::Ignore;
        std::string error;
        OutdatedSide outdated = OutdatedSide::None;
        OutdatedSide loginRejection = OutdatedSide::None;
    };

    PlayStatusDecision DecidePlayStatus(PlayStatusKind status, int statusCode, Phase phase,
                                        bool cacheStatusSent);

    // A PlayerSpawn status begins a loading cycle even when the connection
    // already entered the game. Coalesce repeats while its acknowledgement is pending.
    constexpr bool BeginsSpawnCycle(bool spawnSeen, bool initialized) {
        return !spawnSeen || initialized;
    }

    constexpr int RequestedStreamingRadius(int requested, bool localLoopback, bool initialized) {
        return localLoopback && !initialized ? std::min(requested, 2) : requested;
    }

    template <class ColumnReady>
    bool TerrainFootprintReady(double x, double z, double padding, ColumnReady&& ready) {
        constexpr double blockLimit = std::numeric_limits<int>::max();
        if (!(std::abs(x) + padding <= blockLimit && std::abs(z) + padding <= blockLimit))
            return false;
        const auto chunk = [](double position) {
            return static_cast<int>(std::floor(position / 16.0));
        };
        const int minX = chunk(x - padding), maxX = chunk(x + padding);
        const int minZ = chunk(z - padding), maxZ = chunk(z + padding);
        for (int cx = minX; cx <= maxX; ++cx)
            for (int cz = minZ; cz <= maxZ; ++cz)
                if (!ready(cx, cz))
                    return false;
        return true;
    }

    // Protocol 47 finishes the terrain screen at the first accepted S08 position.
    // Sparse proxy worlds may send fewer than nine columns, or none before S08.
    constexpr bool JavaWorldReady(bool assetsReady, bool positionAcknowledged, bool poseKnown) {
        return assetsReady && positionAcknowledged && poseKnown;
    }

    constexpr bool WorldTransitionObserved(int previousDimension, int dimension, bool java,
                                           uint64_t previousWorld, uint64_t world) {
        return previousDimension != -1 &&
               (previousDimension != dimension || (java && previousWorld != world));
    }

    enum class SpawnTerrain { Wait, Player, Publisher };

    constexpr bool CanAcknowledgeSpawnBeforeTerrain(bool initialRemoteSpawn, bool poseKnown,
                                                    int chunksReceived, int publisherRadius) {
        return initialRemoteSpawn && poseKnown && chunksReceived == 0 && publisherRadius <= 0;
    }

    // A proxy may hold the actual placement until the initialization ACK.
    // Only use the publisher to unblock that ACK when the unconfirmed initial
    // position lies outside the streamed area; never treat it as a player pose.
    template <class ColumnReady>
    SpawnTerrain SelectSpawnTerrain(double x, double z, bool known, bool allowPublisher, int publisherX,
                                    int publisherZ, int radius, ColumnReady&& ready) {
        if (!known)
            return SpawnTerrain::Wait;
        if (TerrainFootprintReady(x, z, 0.5, ready))
            return SpawnTerrain::Player;
        constexpr double bound = std::numeric_limits<int>::max();
        if (!allowPublisher || radius <= 0 || !std::isfinite(x) || !std::isfinite(z) ||
            std::abs(x) >= bound || std::abs(z) >= bound)
            return SpawnTerrain::Wait;
        const double cx = std::floor(x / 16.0), cz = std::floor(z / 16.0);
        if (std::max(std::abs(cx - publisherX), std::abs(cz - publisherZ)) <= double(radius) + 1.0)
            return SpawnTerrain::Wait;
        // Require the center and its eight neighbours, not just an arbitrary
        // chunk count or a single placeholder column.
        return TerrainFootprintReady(publisherX * 16.0 + 8, publisherZ * 16.0 + 8, 16, ready)
                   ? SpawnTerrain::Publisher
                   : SpawnTerrain::Wait;
    }

    std::string DescribeDisconnect(int reason, const std::string& message);

}
