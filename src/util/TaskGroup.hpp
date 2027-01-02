#pragma once
#include "util/ThreadPool.hpp"
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace perlin {
    class StopToken {
    public:
        using Flag = std::atomic<bool>;
        StopToken() = default;
        explicit StopToken(std::shared_ptr<Flag> flag) : flag(std::move(flag)) {}
        bool stop_requested() const noexcept {
            return flag && flag->load(std::memory_order_acquire);
        }

    private:
        std::shared_ptr<Flag> flag;
    };

    // Owned I/O task lane: these jobs can block on sockets, files, or auth and
    // must not occupy the renderer's CPU workers. Reuse a bounded number of
    // threads; the owner cancels cooperative tasks and joins before teardown.
    class TaskGroup {
    public:
        explicit TaskGroup(size_t limit = std::clamp(HardwareThreads(), 2u, 6u))
            : limit(std::max<size_t>(1, limit)) {}
        TaskGroup(const TaskGroup&) = delete;
        TaskGroup& operator=(const TaskGroup&) = delete;
        ~TaskGroup() {
            Shutdown();
        }

        template <class Fn> bool Run(Fn&& task) {
            using Task = std::decay_t<Fn>;
            std::unique_lock lock(mutex);
            if (closed)
                return false;
            // std::function requires a copyable target. Only allocate shared
            // storage for tasks whose captures cannot be copied.
            if constexpr (std::is_copy_constructible_v<Task> && std::is_move_constructible_v<Task>) {
                if constexpr (std::is_invocable_v<Task&, StopToken>) {
                    pending.emplace_back(
                        [owned = Task(std::forward<Fn>(task)), token = StopToken(stop)]() mutable {
                            owned(token);
                        });
                } else {
                    pending.emplace_back(std::forward<Fn>(task));
                }
            } else {
                auto owned = std::make_shared<Task>(std::forward<Fn>(task));
                pending.emplace_back([owned = std::move(owned), token = StopToken(stop)]() mutable {
                    if constexpr (std::is_invocable_v<Task&, StopToken>)
                        (*owned)(token);
                    else
                        (*owned)();
                });
            }
            if (workers.size() < limit && pending.size() > workers.size() - running) {
                try {
                    workers.emplace_back([this] {
                        Worker();
                    });
                } catch (...) {
                    if (workers.empty()) {
                        pending.pop_back();
                        return false;
                    }
                }
            }
            active.store(pending.size() + running, std::memory_order_release);
            lock.unlock();
            ready.notify_one();
            return true;
        }

        void Shutdown() {
            assert(current != this);
            std::lock_guard owner(shutdownMutex);
            {
                std::lock_guard lock(mutex);
                closed = true;
                stop->store(true, std::memory_order_release);
            }
            ready.notify_all();
            for (auto& thread : workers)
                if (thread.joinable())
                    thread.join();
            std::lock_guard lock(mutex);
            workers.clear();
        }
        size_t Active() const {
            return active.load(std::memory_order_acquire);
        }
        size_t WorkerCount() const {
            std::lock_guard lock(mutex);
            return workers.size();
        }
        size_t Failures() const {
            return failures.load(std::memory_order_relaxed);
        }
        void WaitIdle() {
            assert(current != this);
            std::unique_lock lock(mutex);
            idle.wait(lock, [&] {
                return pending.empty() && running == 0;
            });
        }

    private:
        void Worker() {
            NameThisThread("perlin-io");
            current = this;
            for (;;) {
                Work task;
                {
                    std::unique_lock lock(mutex);
                    ready.wait(lock, [&] {
                        return closed || !pending.empty();
                    });
                    if (pending.empty())
                        return;
                    task = std::move(pending.front());
                    pending.pop_front();
                    ++running;
                }
                try {
                    task();
                } catch (...) {
                    ++failures;
                    std::fputs("[perlin-io] background task failed\n", stderr);
                }
                task = {};
                {
                    std::lock_guard lock(mutex);
                    --running;
                    active.store(pending.size() + running, std::memory_order_release);
                    if (running || !pending.empty())
                        continue;
                }
                idle.notify_all();
            }
        }
        const size_t limit;
        std::shared_ptr<StopToken::Flag> stop = std::make_shared<StopToken::Flag>(false);
        mutable std::mutex mutex;
        std::mutex shutdownMutex;
        std::condition_variable ready, idle;
        using Work = std::function<void()>;
        std::deque<Work> pending;
        std::atomic<size_t> active{0};
        std::vector<std::thread> workers;
        size_t running = 0;
        std::atomic<size_t> failures{0};
        bool closed = false;
        inline static thread_local TaskGroup* current = nullptr;
    };

    inline TaskGroup& ProcessTasks() {
        static TaskGroup group;
        return group;
    }
}
