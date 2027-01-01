#include "client/systems/multiplayer/session/PacketObservers.hpp"

#include <utility>

namespace perlin::session {
    void PacketObservers::SetDroppedPackets(std::vector<uint32_t> ids) {
        capture.SetDrops(false, ids);
    }

    void PacketObservers::SetDroppedOutgoing(std::vector<uint32_t> ids) {
        capture.SetDrops(true, ids);
    }

    void PacketObservers::SetRecordTap(RecordTap tap) {
        std::lock_guard<std::mutex> lk(tapMutex);
        recordTap = std::move(tap);
        tapActive.store(static_cast<bool>(recordTap), std::memory_order_release);
    }

    void PacketObservers::RecordTransfer() {
        std::lock_guard<std::mutex> lk(tapMutex);
        if (recordTap)
            recordTap(recording::Incoming, recording::kTransferRecord, {});
    }

    void PacketObservers::SetSentTap(SentTap tap) {
        std::lock_guard<std::mutex> lk(tapMutex);
        sentTap = std::move(tap);
        sentTapActive.store(static_cast<bool>(sentTap), std::memory_order_release);
    }

    void PacketObservers::SetFilter(Filter wanted) {
        std::lock_guard<std::mutex> lk(tapMutex);
        filter = wanted ? std::make_shared<const Filter>(std::move(wanted)) : nullptr;
        filterActive.store(filter != nullptr, std::memory_order_release);
    }

    // Without the lock during the call, because the filter sends packets that run through here again.
    bool PacketObservers::RunFilter(uint32_t id, bool outgoing, std::span<const uint8_t> body) {
        if (!filterActive.load(std::memory_order_acquire))
            return false;
        std::shared_ptr<const Filter> current;
        {
            std::lock_guard<std::mutex> lk(tapMutex);
            current = filter;
        }
        return current && (*current)(id, outgoing, body);
    }

    void PacketObservers::TakeReplayClientEvents(std::vector<ReplayClientEvent>& out) {
        out.insert(out.end(), replayClientEvents.begin(), replayClientEvents.end());
        replayClientEvents.clear();
    }
}
