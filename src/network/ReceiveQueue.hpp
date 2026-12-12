#pragma once

#include "network/Transport.hpp"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <utility>

namespace perlin {
    // FIFO across callback producers; only one consumer per connection.
    class ReceiveQueue {
    public:
        void Push(std::vector<uint8_t> bytes) {
            {
                std::lock_guard lock(mutex);
                if (closed)
                    return;
                pendingBytes += bytes.size();
                queue.push_back({std::move(bytes), NetworkClock::now()});
            }
            cv.notify_one();
        }
        bool Pop(ReceivedBatch& out) {
            std::lock_guard lock(mutex);
            if (queue.empty())
                return false;
            pendingBytes -= queue.front().bytes.size();
            out = std::move(queue.front());
            queue.pop_front();
            return true;
        }
        bool Pop(std::vector<uint8_t>& out) {
            ReceivedBatch batch;
            if (!Pop(batch))
                return false;
            out = std::move(batch.bytes);
            return true;
        }
        bool Wait(std::chrono::milliseconds timeout) {
            std::unique_lock lock(mutex);
            cv.wait_for(lock, timeout, [&] {
                return closed || !queue.empty();
            });
            return !queue.empty();
        }
        void Close() {
            {
                std::lock_guard lock(mutex);
                closed = true;
            }
            cv.notify_all();
        }
        size_t PendingBytes() const {
            std::lock_guard lock(mutex);
            return pendingBytes;
        }

    private:
        mutable std::mutex mutex;
        std::condition_variable cv;
        std::deque<ReceivedBatch> queue;
        size_t pendingBytes = 0;
        bool closed = false;
    };
}
