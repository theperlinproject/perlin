#pragma once

#include "network/Transport.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>

namespace perlin {
    struct PreparedBatch {
        std::vector<uint8_t> bytes;
        NetworkClock::time_point received{}, decoding{}, ready{};
        size_t wireBytes = 0, offset = 0;
        std::string error;
        bool barrier = false;
    };

    // Exactly one receiver/decoder, preserving receive order. The owner alone
    // starts/stops/consumes the worker.
    // A barrier is the last prefetched batch: negotiate new codec state on
    // the owner thread before consuming any more wire bytes.
    class BatchPipeline {
    public:
        using Decoder = std::function<PreparedBatch(ReceivedBatch&&)>;
        BatchPipeline() = default;
        ~BatchPipeline() {
            Stop();
        }
        BatchPipeline(const BatchPipeline&) = delete;
        BatchPipeline& operator=(const BatchPipeline&) = delete;

        bool Start(Transport& transport, Decoder decode) {
            if (worker.joinable() || !transport.SupportsReceiveWait())
                return false;
            stop = false;
            finished = false;
            decoder = std::move(decode);
            try {
                worker = std::thread([this, &transport] {
                    Run(transport);
                });
            } catch (...) {
                finished = true;
                return false;
            }
            return true;
        }
        void Stop() {
            {
                std::lock_guard lock(mutex);
                stop = true;
            }
            space.notify_all();
            if (worker.joinable())
                worker.join();
            std::lock_guard lock(mutex);
            queue.clear();
            decoder = {};
            queuedBytes = 0;
            finished = true;
        }
        bool Active() const {
            return worker.joinable();
        }
        bool Drained() const {
            std::lock_guard lock(mutex);
            return finished && queue.empty();
        }
        bool Pop(PreparedBatch& out) {
            {
                std::lock_guard lock(mutex);
                if (queue.empty())
                    return false;
                queuedBytes -= queue.front().bytes.capacity();
                out = std::move(queue.front());
                queue.pop_front();
            }
            space.notify_one();
            return true;
        }
        // The game thread never waits for a codec worker. If it wins the
        // receive gate and no older prepared batch exists, it can consume the
        // next batch directly instead of introducing a frame of scheduling lag.
        bool PopOrDecode(Transport& transport, PreparedBatch& out) {
            if (Pop(out))
                return true;
            std::unique_lock gate(receiveGate, std::try_to_lock);
            if (!gate.owns_lock())
                return Pop(out);
            if (Pop(out))
                return true;
            if (finished || stop)
                return false;
            ReceivedBatch incoming;
            if (!transport.TryReceiveTimed(incoming))
                return false;
            out = Decode(std::move(incoming));
            if (out.barrier || !out.error.empty()) {
                finished = true;
                space.notify_all();
            }
            return true;
        }
        size_t PendingCount() const {
            std::lock_guard lock(mutex);
            return queue.size();
        }
        size_t PendingBytes() const {
            std::lock_guard lock(mutex);
            return queuedBytes;
        }

    private:
        PreparedBatch Decode(ReceivedBatch incoming) {
            PreparedBatch result;
            const auto received = incoming.received;
            try {
                result = decoder(std::move(incoming));
            } catch (const std::exception& e) {
                result.error = e.what();
                result.received = received;
            } catch (...) {
                result.error = "network batch decoding failed";
                result.received = received;
            }
            result.ready = NetworkClock::now();
            return result;
        }
        void Run(Transport& transport) {
            while (!stop && !finished) {
                {
                    std::unique_lock lock(mutex);
                    space.wait(lock, [&] {
                        return stop || finished || (queue.size() < 128 && queuedBytes < 32u * 1024 * 1024);
                    });
                    if (stop || finished)
                        break;
                }
                bool haveData = false;
                {
                    std::lock_guard gate(receiveGate);
                    if (stop || finished)
                        break;
                    ReceivedBatch incoming;
                    haveData = transport.TryReceiveTimed(incoming);
                    if (haveData) {
                        PreparedBatch result = Decode(std::move(incoming));
                        const bool barrier = result.barrier || !result.error.empty();
                        std::lock_guard lock(mutex);
                        if (stop)
                            break;
                        queuedBytes += result.bytes.capacity();
                        queue.push_back(std::move(result));
                        if (barrier)
                            finished = true;
                    }
                }
                if (!haveData) {
                    if (!transport.IsConnected())
                        break;
                    transport.WaitForData(std::chrono::milliseconds(10));
                }
            }
            finished = true;
        }
        mutable std::mutex mutex;
        std::mutex receiveGate;
        std::condition_variable space;
        std::deque<PreparedBatch> queue;
        size_t queuedBytes = 0;
        Decoder decoder;
        std::thread worker;
        std::atomic<bool> stop{false}, finished{true};
    };
}
