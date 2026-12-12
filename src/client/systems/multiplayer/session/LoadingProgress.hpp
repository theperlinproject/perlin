#pragma once
#include "client/systems/multiplayer/session/Views.hpp"
#include "world/level/chunk/ChunkBounds.hpp"
#include <atomic>
#include <chrono>
#include <mutex>

namespace perlin::session {
    struct LoadingProgress {
        bool Initialized() const;
        int RequestedRadius() const;
        int GrantedRadius() const;
        bool HasStartPosition() const;
        void GetStartPosition(float out[3]) const;
        bool HasSpawn() const;
        int ChunksReceived() const;
        bool HasBlockPosition() const;
        void GetBlockPosition(int out[3]) const;

        void ResetSpawn();

        int maxViewDistance = 32;
        std::atomic<int> grantedRadius{0};
        std::atomic<int64_t> lastColumnMs{0};
        std::chrono::steady_clock::time_point lastFill;
        uint64_t statFilled = 0;

        std::atomic<bool> gotSpawn{false};
        std::atomic<int> chunksReceived{0};
        mutable std::mutex reqMutex;

        std::atomic<bool> initializedSent{false};
        bool startGameSeen = false;
        bool spawnSeen = false;
        bool repeatSpawn = false;
        bool spawnPoseConfirmed = false;
        bool spawnPlacementNeedsPose = false;
        std::atomic<bool> spawnPlacementPending{false};
        std::chrono::steady_clock::time_point spawnAt;
        std::chrono::steady_clock::time_point startGameAt;
        std::atomic<int> viewCenterChunk[2] = {0, 0};
        int viewRadiusChunks = 0;

        uint64_t statLevelChunks = 0, statRequestsSent = 0, statSubChunkReplies = 0, statSubChunksFailed = 0;
        std::atomic<uint64_t> statSubChunksApplied{0};
        std::chrono::steady_clock::time_point lastStatLog;
        float startPos[3] = {0, 0, 0};
        bool haveStartPos = false;
        SeenChunkColumns seenColumns;
        uint64_t statResult[8] = {};

        int lastBlockPos[3] = {0, 0, 0};
        bool haveBlockPos = false;
        int chunkRadius = 8;

        std::atomic<int> lastRequestedChunkRadius{0};
    };
}
