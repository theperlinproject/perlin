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
            std::unique_lock lock(mutex);
            if (stopping || workerCount == 0 || PendingLocked() >= capacity)
                return false;
            (urgent ? urgentJobs : jobs).push_back(std::move(job));
            PublishDepth();
            lock.unlock();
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
            PublishDepth();
            lock.unlock();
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
            if (PendingLocked() >= capacity) {
                ++waitingProducers;
                space.wait(lock, [&] {
                    return stopping || PendingLocked() < capacity;
                });
                --waitingProducers;
            }
            if (stopping)
                return false;
            (urgent ? urgentJobs : jobs).push_back(std::move(job));
            PublishDepth();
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
            PublishDepth();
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
            return publishedDepth.load(std::memory_order_relaxed);
        }
        size_t Capacity() const {
            return capacity;
        }
        // Advisory snapshots only. Admission always rechecks capacity under the queue lock.
        size_t TryAvailable() const {
            return Available();
        }
        size_t Available() const {
            return stopping.load(std::memory_order_acquire) ? 0 : capacity - Pending();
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
            if (count == 1 || workerCount == 0 || maxHelpers == 0 || currentPool == this || Pending() != 0) {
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
            // Skip a busy queue above. Serialize admission with workers going
            // idle so a transient lock collision cannot lose every helper.
            bool wake = false;
            {
                std::lock_guard lock(mutex);
                if (!stopping && PendingLocked() == 0 && running < workerCount) {
                    shared->toWake = std::min({helpers, workerCount - running, capacity}) - 1;
                    jobs.emplace_back(Helper{shared});
                    PublishDepth();
                    wake = true;
                }
            }
            if (wake)
                cv.notify_one();
            shared->Drain();
            // The caller can finish even while unrelated work occupies every
            // worker. Late helpers see closed before touching the caller's body.
            shared->Close();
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
            // Writes are serialized by the pool mutex. The last helpers can
            // skip that mutex entirely once all slots have been assigned.
            std::atomic<size_t> toWake{0};
            const std::function<void(size_t)>* body = nullptr;
            size_t count = 0, grain = 0, ranges = 0;
            std::atomic<size_t> next{0};
            std::atomic<bool> cancelled{false};
            std::exception_ptr error;
            // The low bit closes admission. A helper must acquire its lease before reading body.
            // A single modification order prevents late helpers racing the caller's return.
            std::atomic<size_t> leases{0};
#if !defined(__cpp_lib_atomic_wait) || defined(__EMSCRIPTEN__) || defined(__APPLE__)
            std::mutex waitMutex;
            std::condition_variable finished;
#endif
            bool Enter() {
                auto state = leases.load(std::memory_order_relaxed);
                while (!(state & 1)) {
                    if (leases.compare_exchange_weak(state, state + 2, std::memory_order_acquire,
                                                    std::memory_order_relaxed))
                        return true;
                }
                return false;
            }
            void Leave() {
                if (leases.fetch_sub(2, std::memory_order_acq_rel) != 3)
                    return;
#if defined(__cpp_lib_atomic_wait) && !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
                leases.notify_one();
#else
                std::lock_guard lock(waitMutex);
                finished.notify_one();
#endif
            }
            void Close() {
                const auto active = leases.fetch_or(1, std::memory_order_acq_rel);
                if (!active)
                    return;
#if defined(__cpp_lib_atomic_wait) && !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
                auto state = active | 1;
                while (state != 1) {
                    leases.wait(state, std::memory_order_acquire);
                    state = leases.load(std::memory_order_acquire);
                }
#else
                std::unique_lock lock(waitMutex);
                finished.wait(lock, [&] {
                    return leases.load(std::memory_order_acquire) == 1;
                });
#endif
            }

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
                    if (!cancelled.exchange(true, std::memory_order_relaxed))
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
                if (loop->Done() || loop->cancelled.load(std::memory_order_relaxed))
                    return;
                if (loop->toWake.load(std::memory_order_relaxed))
                    loop->pool->WakeMore(*this);
                if (!loop->Enter())
                    return;
                loop->Drain();
                loop->Leave();
            }
        };
        void WakeMore(const Helper& helper) {
            size_t wake = 0;
            {
                std::lock_guard lock(mutex);
                const size_t taken = running + PendingLocked();
                if (stopping || taken >= workerCount || PendingLocked() >= capacity)
                    return;
                const auto remaining = helper.loop->toWake.load(std::memory_order_relaxed);
                if (!remaining || helper.loop->Done() || helper.loop->cancelled.load(std::memory_order_relaxed))
                    return;
                wake = std::min({remaining, workerCount - taken, capacity - PendingLocked(), size_t{2}});
                for (size_t i = 0; i < wake; ++i) {
                    jobs.push_back(helper);
                    helper.loop->toWake.store(remaining - i - 1, std::memory_order_relaxed);
                }
                if (wake)
                    PublishDepth();
            }
            for (size_t i = 0; i < wake; ++i)
                cv.notify_one();
        }
        void PublishDepth() {
            publishedDepth.store(PendingLocked(), std::memory_order_relaxed);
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
                if (--running || PendingLocked())
                    return;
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
                bool notifyProducer;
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
                    notifyProducer = waitingProducers != 0;
                    PublishDepth();
                    ++running;
                    urgentBurst = urgent ? std::min(urgentBurst + 1, 4u) : 0;
                }
                if (notifyProducer)
                    space.notify_one();
                Execute(std::move(job));
            }
        }

        const size_t capacity;
        bool background, performanceCores;
        std::string name;
        std::vector<std::thread> workers;
        size_t workerCount = 0, running = 0, waitingProducers = 0;
        inline static thread_local ThreadPool* currentPool = nullptr;
        std::deque<std::function<void()>> jobs, urgentJobs;
        mutable std::mutex mutex;
        std::mutex stopMutex;
        std::condition_variable cv, space, idle;
        std::atomic<size_t> failures{0};
        std::atomic<size_t> publishedDepth{0};
        std::atomic<bool> stopping{false};
    };
}
