#include "client/systems/multiplayer/bedrock/ChunkPipeline.hpp"

#include <algorithm>
#include <utility>

namespace perlin::bedrock {
    ChunkPipeline::ChunkPipeline(GameSession& owner) : game(owner) {}

    bool ChunkPipeline::TakeBatch(std::deque<ChunkPacket>& batch) {
        std::unique_lock lock(mutex);
        workerId = std::this_thread::get_id();
        busy = false;
        completionCv.notify_all();
        cv.wait(lock, [&] {
            return stop || !in.empty();
        });
        if (stop) {
            workerId = {};
            completionCv.notify_all();
            return false;
        }
        batch.swap(in);
        activeBytes = std::exchange(queuedBytes, 0);
        activeCount = batch.size();
        busy = true;
        return true;
    }

    bool ChunkPipeline::IsCurrent(const ChunkPacket& packet) {
        std::lock_guard lock(mutex);
        return !stop && packet.cancellation == cancellation;
    }

    void ChunkPipeline::Finish(ChunkPacket& packet) {
        {
            std::lock_guard lock(mutex);
            activeBytes -= packet.body.size();
            std::vector<uint8_t>().swap(packet.body);
            --activeCount;
            completed = std::max(completed, packet.sequence);
        }
        completionCv.notify_all();
    }

    void ChunkPipeline::WaitUntilIdle() {
        std::unique_lock lock(mutex);
        // Replay callers need a bounded wait even if decoding stalls.
        completionCv.wait_for(lock, std::chrono::seconds(2), [&] {
            return in.empty() && !busy;
        });
    }

    bool ChunkPipeline::Idle() {
        std::lock_guard lock(mutex);
        return in.empty() && !busy;
    }

    ChunkPipeline::BarrierResult ChunkPipeline::WaitForEarlierWork(const Level& level, uint64_t generation) {
        std::unique_lock lock(mutex);
        if (stop)
            return BarrierResult::Cancelled;
        // A sent-packet observer cannot synchronously read the unfinished world
        // dispatch that is calling it, or reorder an entire UI lifecycle safely.
        if (workerId == std::this_thread::get_id())
            return BarrierResult::Reentrant;
        const uint64_t watermark = submitted;
        const uint64_t initialCancellation = cancellation;
        ++barrierWaiters;
        completionCv.notify_all();
        completionCv.wait(lock, [&] {
            return completed >= watermark || cancellation != initialCancellation || stop;
        });
        --barrierWaiters;
        if (cancellation != initialCancellation || stop || generation != level.IngestGeneration())
            return BarrierResult::Cancelled;
        return BarrierResult::Ready;
    }

    bool ChunkPipeline::Backpressured() {
        std::lock_guard lock(mutex);
#ifdef PERLIN_MOBILE
        constexpr size_t maxBytes = (sizeof(void*) == 4 ? 4u : 8u) << 20;
#else
        constexpr size_t maxBytes = 16u << 20;
#endif
        return queuedBytes + activeBytes >= maxBytes || in.size() + activeCount >= 512;
    }

    void ChunkPipeline::CancelQueuedWorkLocked() {
        in.clear();
        queuedBytes = 0;
        ++cancellation;
        completed = submitted;
    }

    void ChunkPipeline::CancelQueuedWork() {
        {
            std::lock_guard lock(mutex);
            CancelQueuedWorkLocked();
        }
        completionCv.notify_all();
    }

    bool ChunkPipeline::Rewind(Level& level, int64_t epoch) {
        // Enqueue must not observe the new generation before old packets are cancelled.
        std::lock_guard lock(mutex);
        if (!level.RewindTo(epoch))
            return false;
        CancelQueuedWorkLocked();
        return true;
    }

    void ChunkPipeline::ClearBlobWaits() {
        std::lock_guard lock(blobMutex);
        blobWaits.clear();
        blobWaiters.clear();
    }

    void ChunkPipeline::ClearRequests() {
        requestedSlots.clear();
        colPending.clear();
        retries.clear();
        inflight.clear();
        reqQueue.clear();
        reqQueueFar.clear();
    }

    void ChunkPipeline::ClearColumns() {
        ClearRequests();
        columns.clear();
        std::fill_n(lodScanCentre, 2, INT32_MIN);
    }

    const std::vector<uint8_t>& ChunkPipeline::SubChunkBody::Bytes() const {
        return borrowed ? *borrowed : owned;
    }

    ChunkPipeline::NearestQueue::NearestQueue() : set(Less{this}) {}

    void ChunkPipeline::NearestQueue::SetCenter(int x, int z) {
        if (x == cx && z == cz)
            return;
        std::vector<Key> all(set.begin(), set.end());
        set.clear();
        cx = x;
        cz = z;
        set.insert(all.begin(), all.end());
    }

    void ChunkPipeline::NearestQueue::push(const Key& k) {
        set.insert(k);
    }

    bool ChunkPipeline::NearestQueue::empty() const {
        return set.empty();
    }

    size_t ChunkPipeline::NearestQueue::size() const {
        return set.size();
    }

    ChunkPipeline::NearestQueue::Key ChunkPipeline::NearestQueue::front() const {
        return *set.begin();
    }

    void ChunkPipeline::NearestQueue::pop() {
        set.erase(set.begin());
    }

    void ChunkPipeline::NearestQueue::clear() {
        set.clear();
    }

    bool ChunkPipeline::NearestQueue::Less::operator()(const Key& a, const Key& b) const {
        const auto d = [this](const Key& k) {
            const long long dx = std::get<1>(k) - q->cx, dz = std::get<3>(k) - q->cz;
            return dx * dx + dz * dz;
        };
        const long long da = d(a), db = d(b);
        if (da != db)
            return da < db;
        return std::tie(std::get<0>(a), std::get<1>(a), std::get<3>(a), std::get<2>(a)) <
               std::tie(std::get<0>(b), std::get<1>(b), std::get<3>(b), std::get<2>(b));
    }

}
