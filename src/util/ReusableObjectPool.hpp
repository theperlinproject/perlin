#pragma once
#include <cstddef>
#include <memory>
#include <mutex>
#include <vector>

namespace perlin {
    // Completed render objects can cross threads and be retained by caches.
    // Return their backing allocations only when the last consumer is done.
    // Weak ownership allows safe late releases after the renderer is destroyed.
    template <class T> class ReusableObjectPool {
        struct State {
            explicit State(size_t slots, size_t bytes) : maxSlots(slots), maxBytes(bytes) {
                idle.reserve(slots);
            }
            struct Entry {
                std::unique_ptr<T> object;
                size_t bytes;
            };
            std::mutex mutex;
            std::vector<Entry> idle;
            size_t retained = 0;
            const size_t maxSlots, maxBytes;
        };
        std::shared_ptr<State> state;

    public:
        explicit ReusableObjectPool(size_t slots, size_t bytes)
            : state(std::make_shared<State>(slots, bytes)) {}
        std::shared_ptr<T> Acquire() {
            std::unique_ptr<T> object;
            {
                std::lock_guard lock(state->mutex);
                if (!state->idle.empty()) {
                    auto& entry = state->idle.back();
                    state->retained -= entry.bytes;
                    object = std::move(entry.object);
                    state->idle.pop_back();
                }
            }
            if (!object)
                object = std::make_unique<T>();
            return std::shared_ptr<T>(
                object.release(), [weak = std::weak_ptr<State>(state)](T* value) noexcept {
                    std::unique_ptr<T> owned(value);
                    if (auto s = weak.lock()) {
                        const size_t bytes = owned->RetainedBytes();
                        std::lock_guard lock(s->mutex);
                        if (s->idle.size() < s->maxSlots && bytes <= s->maxBytes - s->retained) {
                            s->retained += bytes;
                            s->idle.push_back({std::move(owned), bytes});
                        }
                    }
                });
        }
        void ClearIdle() {
            std::vector<typename State::Entry> old;
            old.reserve(state->maxSlots);
            {
                std::lock_guard lock(state->mutex);
                old.swap(state->idle);
                state->retained = 0;
            }
        }
        size_t RetainedBytes() const {
            std::lock_guard lock(state->mutex);
            return state->retained;
        }
    };
}
