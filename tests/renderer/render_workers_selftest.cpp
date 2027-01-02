#include "util/ThreadPool.hpp"
#include "util/FairSharedMutex.hpp"
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <future>
#include <numeric>
#include <random>
#include <vector>

TEST(RenderWorkers, NearChunksAreUrgent) {
    using namespace perlin;
    for (int cam = -80; cam <= 80; ++cam)
        for (int pos = -10; pos <= 10; ++pos) {
            const int chunk = (cam - (cam < 0 ? 15 : 0)) / 16;
            if (std::abs(pos * 16 + 8 - cam) <= 40)
                EXPECT_TRUE(HasUrgentMesh(chunk, -3, [&](int x, int z) {
                    return x == pos && z == -3;
                }));
        }
    int probes = 0;
    EXPECT_FALSE(HasUrgentMesh(0, 0, [&](int, int) {
        ++probes;
        return false;
    }));
    EXPECT_EQ(probes, 49);
}

TEST(RenderWorkers, WorkerCounts) {
    using namespace perlin;
    for (unsigned c = 1; c <= 256; ++c)
        for (bool mobile : {false, true}) {
            const auto p = ChooseRenderWorkers(c, mobile);
            EXPECT_GE(p.mesh, 1);
            EXPECT_LE(p.mesh, (mobile ? 4u : 16u));
            EXPECT_LE(p.decode, 4);
            EXPECT_GE(p.generation, 1);
            EXPECT_GE(p.uploadBytes, (4ull << 20));
            if (c >= 4)
                EXPECT_LE(p.mesh + p.decode + p.generation, c - 2);
        }
    EXPECT_EQ(TerrainPageBytes(1ull << 30, 4, false), (16ull << 20));
}

TEST(RenderWorkers, PageAndUploadSizes) {
    using namespace perlin;
    EXPECT_EQ(TerrainPageBytes(4ull << 30, 4, false), (32ull << 20));
    EXPECT_EQ(TerrainPageBytes(16ull << 30, 16, false), (256ull << 20));
    EXPECT_EQ(ChooseRenderWorkers(2, false, true).mesh, 1);
    EXPECT_EQ(ChooseRenderWorkers(6, false, true).mesh, 2);
    EXPECT_EQ(ChooseRenderWorkers(12, false, true).mesh, 3);
    EXPECT_EQ(ChooseRenderWorkers(12, false, true).generation, 2);
    EXPECT_EQ(ChooseRenderWorkers(12, false, true).uploadBytes, (8ull << 20));
    if (sizeof(void*) >= 8) {
        EXPECT_EQ(ChooseRenderWorkers(12, false).general, 8);
        EXPECT_EQ(ChooseRenderWorkers(6, false).general, 4);
    }
    EXPECT_LE(ChooseRenderWorkers(12, false, false, true).general, 2);
    EXPECT_EQ(ChooseRenderWorkers(4, false).decode, 0);
    EXPECT_EQ(ChooseRenderWorkers(4, false).mesh, 1);
    EXPECT_EQ(WorkerOverride("0", 4, 0, 32), 0);
    EXPECT_EQ(WorkerOverride("3bad", 4, 0, 32), 4);
    EXPECT_EQ(WorkerOverride("-1", 4, 0, 32), 4);
    EXPECT_LT(MeshMaintenanceMs(80, 120), MeshMaintenanceMs(16, 60));
    EXPECT_TRUE(CanUploadMesh(0, 100, 10, 0));
    EXPECT_FALSE(CanUploadMesh(100, 1, 10, 1));
    EXPECT_TRUE(CanUploadMesh(4, 6, 10, 1));
}

TEST(RenderWorkers, LongFramesKeepTheMeshWorkersBusy) {
    using perlin::MeshJobsInFlight;
    EXPECT_EQ(MeshJobsInFlight(4, 16.0, 0.0, false), 8u) << "nothing measured yet";
    EXPECT_EQ(MeshJobsInFlight(4, 2.0, 4.0, false), 8u);
    EXPECT_EQ(MeshJobsInFlight(4, 16.0, 4.0, false), 20u);
    EXPECT_EQ(MeshJobsInFlight(1, 40.0, 4.0, false), 11u);
    EXPECT_EQ(MeshJobsInFlight(4, 200.0, 0.01, false), 48u) << "the finished meshes of one frame stay few";
    EXPECT_EQ(MeshJobsInFlight(2, 200.0, 1.0, true), 8u);
}

TEST(RenderWorkers, LoopsVisitEveryItemOnce) {
    using namespace perlin;
    for (size_t threads : {0u, 1u, 2u, 4u, 8u}) {
        ThreadPool pool(threads);
        std::vector<std::atomic<unsigned>> counts(10000);
        for (int repeat = 0; repeat < 10; ++repeat)
            pool.ParallelFor(counts.size(), [&](size_t i) {
                ++counts[i];
            });
        for (auto& c : counts)
            EXPECT_EQ(c, 10);
        const auto caller = std::this_thread::get_id();
        pool.ParallelFor(
            1000,
            [&](size_t) {
                EXPECT_EQ(std::this_thread::get_id(), caller);
            },
            0);
        if (threads) {
            std::promise<void> done;
            auto ready = done.get_future();
            pool.Submit([&] {
                pool.ParallelFor(100, [&](size_t i) {
                    ++counts[i];
                });
                done.set_value();
            });
            EXPECT_EQ(ready.wait_for(std::chrono::seconds(3)), std::future_status::ready);
        }
    }
}

TEST(RenderWorkers, HelpersWakeEachOtherUntilAllWork) {
    using namespace perlin;
    for (size_t threads : {1u, 2u, 3u, 7u}) {
        ThreadPool pool(threads);
        for (int repeat = 0; repeat < 20; ++repeat) {
            std::atomic<size_t> present{0};
            std::atomic<bool> late{false};
            // Each item waits for all threads, so nobody can do the work of another one.
            pool.ParallelFor(threads + 1, [&](size_t) {
                ++present;
                const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (present < threads + 1 && !late)
                    if (std::chrono::steady_clock::now() > limit)
                        late = true;
                    else
                        std::this_thread::yield();
            });
            ASSERT_FALSE(late) << threads << " helpers, only " << present << " came";
            pool.WaitIdle();
        }
    }
}

TEST(RenderWorkers, ReadersAndWritersTakeTurns) {
    using namespace perlin;
    FairSharedMutex level;
    int data = 0;
    std::vector<std::thread> group;
    for (int i = 0; i < 6; ++i)
        group.emplace_back([&, i] {
            for (int j = 0; j < 10000; ++j) {
                if (i < 2) {
                    std::unique_lock lock(level);
                    ++data;
                } else {
                    std::shared_lock lock(level);
                    EXPECT_GE(data, 0);
                    EXPECT_LE(data, 20000);
                }
            }
        });
    for (auto& thread : group)
        thread.join();
    EXPECT_EQ(data, 20000);
    EXPECT_TRUE(level.try_lock_shared());
    level.unlock_shared();
}

TEST(RenderWorkers, MeshQueueSelectsTheNearest) {
    using namespace perlin;
    // Count real comparison calls in the production prefix selector vs full sorting.
    std::vector<unsigned> pending(65536);
    std::iota(pending.begin(), pending.end(), 0);
    std::mt19937 rng(8675309);
    std::shuffle(pending.begin(), pending.end(), rng);
    auto baseline = pending;
    uint64_t fullComparisons = 0, prefixComparisons = 0;
    std::sort(baseline.begin(), baseline.end(), [&](unsigned a, unsigned b) {
        ++fullComparisons;
        return a < b;
    });
    baseline.resize(128);
    SelectMeshQueue(pending, 128, [&](unsigned a, unsigned b) {
        ++prefixComparisons;
        return a < b;
    });
    EXPECT_EQ(pending, baseline);
    EXPECT_LT(prefixComparisons, fullComparisons);
}

TEST(RenderWorkers, CallersOnlyDoTheirOwnWork) {
    using namespace perlin;

    // Controlled queue order and starvation prevention.
    ThreadPool pool(1);
    std::promise<void> release, started, finished;
    auto gate = release.get_future();
    auto began = started.get_future();
    auto end = finished.get_future();
    std::vector<int> order;
    pool.Submit([&] {
        started.set_value();
        gate.wait();
    });
    began.wait();
    int callerWork = 0;
    for (int i = 0; i < 64; ++i)
        pool.ParallelFor(512, [&](size_t) {
            ++callerWork;
        });
    EXPECT_EQ(callerWork, 64 * 512);
    EXPECT_EQ(pool.Pending(), 0);
    pool.Submit([&] {
        order.push_back(0);
    });
    for (int i = 1; i <= 8; i++)
        pool.Submit(
            [&, i] {
                order.push_back(i);
            },
            true);
    pool.Submit([&] {
        order.push_back(9);
        finished.set_value();
    });
    release.set_value();
    end.wait();
    pool.Stop();
    ASSERT_EQ(order.size(), 10);
    EXPECT_EQ(order[0], 1);
    EXPECT_EQ(order[4], 0);
}

TEST(RenderWorkers, ExceptionsCloseHelperAdmissionBeforeReturn) {
    perlin::ThreadPool pool(4, false, "loop-test", false, 16);
    for (int trial = 0; trial < 200; ++trial) {
        std::atomic<int> active{0};
        EXPECT_THROW(pool.ParallelFor(512, [&](size_t i) {
            if (i == 17)
                throw 17;
            ++active;
            std::this_thread::yield();
            --active;
        }), int);
        EXPECT_EQ(active.load(), 0);
    }
    pool.WaitIdle();
    EXPECT_EQ(pool.Pending(), 0u);
    EXPECT_EQ(pool.TryAvailable(), pool.Capacity());
    pool.Stop();
    EXPECT_EQ(pool.Available(), 0u);
}
