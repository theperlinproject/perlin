#pragma once
#include <atomic>
#include <cassert>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <deque>
#include <queue>
#include "util/RenderWorkerBudget.hpp"
#include "util/Platform.hpp"
#include "util/ThreadName.hpp"
#include <thread>
#include <span>
#include <vector>

#if defined(_WIN32)
extern "C" {
__declspec(dllimport) void* __stdcall GetCurrentThread(void);
__declspec(dllimport) int __stdcall SetThreadPriority(void*, int);
}
#elif defined(__linux__) || defined(__ANDROID__)
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <fstream>
#include <string>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace perlin {
    inline void LowerThreadPriority() {
#if defined(_WIN32)
        SetThreadPriority(GetCurrentThread(), -2);
#elif defined(__linux__) || defined(__ANDROID__)
        setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 5);
#elif defined(__APPLE__)
        pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#endif
    }

    // Android phones mix core types (efficiency, mid, prime). A busy background pool is kept on the mid
    // and big cores, where a chunk mesh takes a fraction of the time it does on an efficiency core, and
    // off a lone prime core when there are other big cores, so the game thread keeps that one. No effect
    // on a single-type CPU or elsewhere.
    inline void PreferPerformanceCores() {
#if defined(__ANDROID__)
        struct Choice {
            cpu_set_t set;
            int count = 0;
        };
        static const Choice choice = [] {
            Choice c;
            CPU_ZERO(&c.set);
            const long cpus = sysconf(_SC_NPROCESSORS_CONF);
            std::vector<long> freq;
            for (long i = 0; i < cpus && i < CPU_SETSIZE; i++) {
                std::ifstream in("/sys/devices/system/cpu/cpu" + std::to_string(i) +
                                 "/cpufreq/cpuinfo_max_freq");
                long khz = 0;
                in >> khz;
                freq.push_back(in ? khz : 0);
            }
            long lowest = 0, highest = 0;
            for (long f : freq)
                if (f > 0) {
                    lowest = lowest ? std::min(lowest, f) : f;
                    highest = std::max(highest, f);
                }
            if (!lowest || lowest == highest)
                return c;
            int big = 0, prime = 0;
            for (long f : freq) {
                big += f > lowest;
                prime += f == highest;
            }
            const bool skipPrime = prime == 1 && big >= 3;
            for (size_t i = 0; i < freq.size(); i++)
                if (freq[i] > lowest && !(skipPrime && freq[i] == highest)) {
                    CPU_SET(static_cast<int>(i), &c.set);
                    c.count++;
                }
            return c;
        }();
        if (choice.count >= 2)
            sched_setaffinity(0, sizeof(choice.set), &choice.set);
#endif
    }

    inline unsigned HardwareThreads() {
#ifdef __EMSCRIPTEN__
        return std::clamp(std::thread::hardware_concurrency(), 1u, 4u);
#elif defined(__linux__) || defined(__ANDROID__)
        cpu_set_t allowed;
        CPU_ZERO(&allowed);
        if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0) {
            const unsigned count = static_cast<unsigned>(CPU_COUNT(&allowed));
            if (count)
                return count;
        }
        return std::max(1u, std::thread::hardware_concurrency());
#else
        return std::max(1u, std::thread::hardware_concurrency());
#endif
    }

#ifdef __ANDROID__
    RenderWorkerBudget DefaultRenderWorkers();
#else
    inline RenderWorkerBudget DefaultRenderWorkers() {
#ifdef PERLIN_MOBILE
        constexpr bool mobile = true;
#else
        constexpr bool mobile = false;
#endif
#ifdef __EMSCRIPTEN__
        constexpr bool browser = true;
#else
        constexpr bool browser = false;
#endif
        return ChooseRenderWorkers(HardwareThreads(), mobile, browser);
    }
#endif
    inline unsigned BackgroundThreads() {
        return DefaultRenderWorkers().assets;
    }

    // CPU work lane. A bounded queue protects the render thread from growing
    // an unlimited backlog. Use TrySubmit on latency-sensitive producers.
    // Stop is owner-only and drains every accepted job; workers never join
    // themselves. ParallelFor participates on the caller and propagates errors.
    class ThreadPool {
    public:
        explicit ThreadPool(size_t count, bool background = false, const char* name = "perlin-pool",
                            bool performanceCores = false, size_t capacity = 256)
            : capacity(std::max<size_t>(1, capacity)), background(background),
              performanceCores(performanceCores), name(name) {
            try {
                workers.reserve(count);
                for (size_t i = 0; i < count; ++i)
                    workers.emplace_back([this] {
                        Run();
                    });
                workerCount = workers.size();
            } catch (...) {
                Stop();
                throw;
            }
        }
        ThreadPool(const ThreadPool&) = delete;
        ThreadPool& operator=(const ThreadPool&) = delete;
        ~ThreadPool() {
            Stop();
        }

        // A failed TrySubmit never moves the supplied job.
        bool TrySubmit(std::function<void()>& job, bool urgent = false) {
            std::lock_guard lock(mutex);
            if (stopping || workerCount == 0 || PendingLocked() >= capacity)
                return false;
            (urgent ? urgentJobs : jobs).push_back(std::move(job));
            cv.notify_one();
            return true;
        }
        bool TrySubmit(std::function<void()>&& job, bool urgent = false) {
            return TrySubmit(job, urgent);
        }

        // Optional render work can retry next frame even when another
        // producer has the queue locked. Never execute inline.
        bool TrySubmitImmediate(std::function<void()> job) {
            std::unique_lock lock(mutex, std::try_to_lock);
            if (!lock.owns_lock() || stopping || workerCount == 0 || PendingLocked() >= capacity)
                return false;
            jobs.push_back(std::move(job));
            cv.notify_one();
            return true;
        }

        // Non-frame producers can wait for capacity. Zero-worker pools and
        // nested submissions run inline rather than deadlocking their owner.
        bool Submit(std::function<void()> job, bool urgent = false) {
            std::unique_lock lock(mutex);
            if (stopping)
                return false;
            if (workerCount == 0 || currentPool == this) {
                ++running;
                lock.unlock();
                Execute(std::move(job));
                return true;
            }
            space.wait(lock, [&] {
                return stopping || PendingLocked() < capacity;
            });
            if (stopping)
                return false;
            (urgent ? urgentJobs : jobs).push_back(std::move(job));
            lock.unlock();
            cv.notify_one();
            return true;
        }

        struct Job {
            std::function<void()> work;
            bool urgent = false;
        };
        bool TrySubmitBatch(std::span<Job> batch) {
            if (batch.empty())
                return true;
            std::unique_lock lock(mutex);
            if (stopping || workerCount == 0 || batch.size() > capacity - PendingLocked())
                return false;
            const size_t wake = std::min(batch.size(), workerCount);
            for (auto& job : batch)
                (job.urgent ? urgentJobs : jobs).push_back(std::move(job.work));
            lock.unlock();
            for (size_t i = 0; i < wake; ++i)
                cv.notify_one();
            return true;
        }
        bool SubmitBatch(std::span<Job> batch) {
            // Most submissions are a small batch and take the lock just once.
            if (TrySubmitBatch(batch))
                return true;
            for (auto& job : batch)
                if (!Submit(std::move(job.work), job.urgent))
                    return false;
            return true;
        }

        size_t Size() const {
            return workerCount;
        }
        size_t Pending() const {
            std::lock_guard lock(mutex);
            return PendingLocked();
        }
        size_t Capacity() const {
            return capacity;
        }
        // A render producer can retry next frame without waiting for a
        // worker to finish taking a job from the queue.
        size_t TryAvailable() const {
            std::unique_lock lock(mutex, std::try_to_lock);
            return !lock.owns_lock() || stopping ? 0 : capacity - PendingLocked();
        }
        size_t Available() const {
            std::lock_guard lock(mutex);
            return stopping ? 0 : capacity - PendingLocked();
        }
        size_t Failures() const {
            return failures.load(std::memory_order_relaxed);
        }
        void WaitIdle() {
            // Workers cannot wait for themselves (or all their peers).
            assert(currentPool != this);
            std::unique_lock lock(mutex);
            idle.wait(lock, [&] {
                return PendingLocked() == 0 && running == 0;
            });
        }

        void ParallelFor(size_t count, const std::function<void(size_t)>& body,
                         size_t maxHelpers = SIZE_MAX) {
            if (count == 0)
                return;
            if (count == 1 || workerCount == 0 || maxHelpers == 0 || currentPool == this) {
                for (size_t i = 0; i < count; ++i)
                    body(i);
                return;
            }
            const size_t helpers = std::min({workerCount, count - 1, maxHelpers});
            auto shared = std::make_shared<Loop>();
            shared->pool = this;
            shared->body = &body;
            shared->count = count;
            shared->grain = ParallelWorkGrain(count, helpers + 1);
            shared->ranges = count / shared->grain + (count % shared->grain != 0);
            // Frame work expires as soon as the caller drains the ranges.
            // Never queue stale helpers behind unrelated work or wait for
            // the queue mutex when this thread can make progress itself.
            bool wake = false;
            {
                std::unique_lock lock(mutex, std::try_to_lock);
                if (lock.owns_lock() && !stopping && PendingLocked() == 0 && running < workerCount) {
                    shared->toWake = std::min({helpers, workerCount - running, capacity}) - 1;
                    jobs.emplace_back(Helper{shared});
                    wake = true;
                }
            }
            if (wake)
                cv.notify_one();
            shared->Drain();
            // The caller can finish even while unrelated work occupies every
            // worker. Late helpers see closed before touching the caller's body.
            std::unique_lock lock(shared->m);
            shared->closed = true;
            shared->cv.wait(lock, [&] {
                return shared->active == 0;
            });
            if (shared->error)
                std::rethrow_exception(shared->error);
        }

        void Stop() {
            assert(currentPool != this);
            std::lock_guard owner(stopMutex);
            {
                std::lock_guard lock(mutex);
                stopping = true;
            }
            cv.notify_all();
            space.notify_all();
            for (auto& t : workers)
                if (t.joinable())
                    t.join();
            WaitIdle();
            workers.clear();
        }

    private:
        struct Loop {
            ThreadPool* pool = nullptr;
            size_t toWake = 0; // helpers that may still join, under the mutex of the pool
            const std::function<void(size_t)>* body = nullptr;
            size_t count = 0, grain = 0, ranges = 0;
            std::atomic<size_t> next{0};
            std::atomic<bool> cancelled{false};
            size_t active = 0;
            bool closed = false;
            std::exception_ptr error;
            std::mutex m;
            std::condition_variable cv;

            bool Done() const {
                return next.load(std::memory_order_relaxed) >= ranges;
            }
            void Drain() {
                try {
                    while (!cancelled.load(std::memory_order_relaxed)) {
                        const size_t n = next.fetch_add(1, std::memory_order_relaxed);
                        if (n >= ranges)
                            break;
                        const size_t first = n * grain;
                        const size_t end = first + std::min(grain, count - first);
                        for (size_t i = first; i < end; ++i)
                            (*body)(i);
                    }
                } catch (...) {
                    cancelled.store(true, std::memory_order_relaxed);
                    std::lock_guard lock(m);
                    if (!error)
                        error = std::current_exception();
                }
            }
        };
        // Waking a thread costs the one that wakes it. The caller of a loop wakes one helper and starts
        // to work; each helper wakes up to two more while ranges are left. One pointer fits into the job
        // without another allocation.
        struct Helper {
            std::shared_ptr<Loop> loop;

            void operator()() const {
                if (loop->Done())
                    return;
                loop->pool->WakeMore(*this);
                {
                    std::lock_guard lock(loop->m);
                    if (loop->closed || loop->Done())
                        return;
                    ++loop->active;
                }
                loop->Drain();
                std::lock_guard lock(loop->m);
                if (--loop->active == 0 && loop->closed)
                    loop->cv.notify_one();
            }
        };
        void WakeMore(const Helper& helper) {
            size_t wake = 0;
            {
                std::lock_guard lock(mutex);
                const size_t taken = running + PendingLocked();
                if (stopping || taken >= workerCount || PendingLocked() >= capacity)
                    return;
                wake = std::min(
                    {helper.loop->toWake, workerCount - taken, capacity - PendingLocked(), size_t{2}});
                for (size_t i = 0; i < wake; ++i) {
                    jobs.push_back(helper);
                    --helper.loop->toWake;
                }
            }
            for (size_t i = 0; i < wake; ++i)
                cv.notify_one();
        }
        size_t PendingLocked() const {
            return jobs.size() + urgentJobs.size();
        }
        void Execute(std::function<void()> job) {
            auto* previous = currentPool;
            currentPool = this;
            try {
                job();
            } catch (...) {
                ++failures;
                std::fprintf(stderr, "[%s] background task failed\n", name.c_str());
            }
            // Destroy captures before declaring idle so their resource lifetime
            // cannot outlive an owner's successful drain.
            job = {};
            currentPool = previous;
            {
                std::lock_guard lock(mutex);
                --running;
            }
            idle.notify_all();
        }
        void Run() {
            if (background)
                LowerThreadPriority();
            if (performanceCores)
                PreferPerformanceCores();
            NameThisThread(name.c_str());
            unsigned urgentBurst = 0;
            for (;;) {
                std::function<void()> job;
                {
                    std::unique_lock lock(mutex);
                    cv.wait(lock, [&] {
                        return stopping || PendingLocked() != 0;
                    });
                    if (stopping && PendingLocked() == 0)
                        return;
                    const bool urgent = !urgentJobs.empty() && (jobs.empty() || urgentBurst < 4);
                    auto& queue = urgent ? urgentJobs : jobs;
                    job = std::move(queue.front());
                    queue.pop_front();
                    ++running;
                    urgentBurst = urgent ? std::min(urgentBurst + 1, 4u) : 0;
                }
                space.notify_one();
                Execute(std::move(job));
            }
        }

        const size_t capacity;
        bool background, performanceCores;
        std::string name;
        std::vector<std::thread> workers;
        size_t workerCount = 0, running = 0;
        inline static thread_local ThreadPool* currentPool = nullptr;
        std::deque<std::function<void()>> jobs, urgentJobs;
        mutable std::mutex mutex;
        std::mutex stopMutex;
        std::condition_variable cv, space, idle;
        std::atomic<size_t> failures{0};
        bool stopping = false;
    };
}
