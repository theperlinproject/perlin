#pragma once
#include "client/systems/multiplayer/session/Views.hpp"
#include "network/bedrock/PacketDispatcher.hpp"
#include <atomic>
#include <functional>
#include <mutex>
#include <vector>

namespace perlin::session {
    struct PacketObservers {
        using SentTap = std::function<void(uint32_t id, const std::vector<uint8_t>& body)>;
        using RecordTap = std::function<void(int dir, uint32_t id, const std::vector<uint8_t>& body)>;
        using PacketHandler = std::function<void(uint32_t id, const std::vector<uint8_t>& body)>;
        PacketHandler onPacket;
        RecordTap recordTap;
        SentTap sentTap;
        std::atomic<bool> sentTapActive{false};
        std::mutex tapMutex;
        std::atomic<bool> tapActive{false};
        bool replayMode = false;
        net::PacketDispatcher replayClientDispatcher;
        bool replayClientReady = false;
        std::vector<ReplayClientEvent> replayClientEvents;
        std::mutex dropMutex;
        std::vector<uint32_t> dropped;
        std::atomic<bool> dropActive{false};
        std::vector<uint32_t> droppedOut;
        std::atomic<bool> dropOutActive{false};
    };
}
