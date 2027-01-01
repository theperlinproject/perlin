#pragma once
#include "client/systems/multiplayer/session/PacketCapture.hpp"
#include "client/systems/replay/PacketRecording.hpp"
#include "client/systems/multiplayer/BlobCache.hpp"
#include "client/systems/multiplayer/session/Views.hpp"
#include "network/bedrock/PacketDispatcher.hpp"
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace perlin::session {
    struct PacketObservers {
        using SentTap = std::function<void(uint32_t id, const std::vector<uint8_t>& body)>;
        using RecordTap = recording::Tap;
        // True when it took the packet, and delivers whatever it wants in its place itself.
        using Filter = std::function<bool(uint32_t id, bool outgoing, std::span<const uint8_t> body)>;
        PacketCapture capture;
        bool Intercept(uint32_t id, bool outgoing, std::span<const uint8_t> body) {
            return capture.Hold(id, outgoing, body) || RunFilter(id, outgoing, body);
        }
        void SetFilter(Filter wanted);

        void SetDroppedPackets(std::vector<uint32_t> ids);
        void SetDroppedOutgoing(std::vector<uint32_t> ids);
        void SetRecordTap(RecordTap tap);
        // Tells a recording that the packets of another server follow.
        void RecordTransfer();
        void SetSentTap(SentTap tap);
        void TakeReplayClientEvents(std::vector<ReplayClientEvent>& out);

        std::shared_ptr<const Filter> filter;
        std::atomic<bool> filterActive{false};
        RecordTap recordTap;
        SentTap sentTap;
        std::atomic<bool> sentTapActive{false};
        std::mutex tapMutex;
        std::atomic<bool> tapActive{false};
        // Servers with a client cache send the hashes of terrain the player already has. A recording
        // stores the blobs behind them, and a replay reads them from there.
        std::mutex blobMutex;
        std::unordered_set<uint64_t> usedBlobs;
        std::shared_ptr<BlobCache> recordedBlobs;
        std::shared_ptr<BlobCache> replayBlobs; // set before the replay starts
        bool replayMode = false;
        // While set, a change of dimension leaves the blocks alone: the world was kept from later on in
        // the replay, and these packets only catch the rest of the session up with it.
        bool worldRetained = false;
        net::PacketDispatcher replayClientDispatcher;
        bool replayClientReady = false;
        std::vector<ReplayClientEvent> replayClientEvents;

    private:
        bool RunFilter(uint32_t id, bool outgoing, std::span<const uint8_t> body);
    };
}
