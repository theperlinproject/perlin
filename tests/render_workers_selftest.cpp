#ifdef NDEBUG
#undef NDEBUG
#endif
#include "util/ThreadPool.hpp"
#include <cassert>
#include <atomic>
#include <chrono>
#include <future>
#include <numeric>
#include <random>
#include <iostream>
#include <vector>

int main() {
    using namespace perlin;
    for (unsigned c = 1; c <= 256; ++c)
        for (bool mobile : {false, true}) {
            const auto p = ChooseRenderWorkers(c, mobile);
            assert(p.mesh >= 1 && p.mesh <= (mobile ? 4u : 16u));
            assert(p.decode <= 4 && p.generation >= 1 && p.uploadBytes >= (4ull << 20));
            if (c >= 4)
                assert(p.mesh + p.decode + p.generation <= c - 2);
        }
    assert(TerrainPageBytes(1ull << 30, 4, false) == (16ull << 20));
    assert(TerrainPageBytes(4ull << 30, 4, false) == (32ull << 20));
    assert(TerrainPageBytes(16ull << 30, 16, false) == (256ull << 20));
    assert(ChooseRenderWorkers(2, false, true).mesh == 1);
    assert(ChooseRenderWorkers(6, false, true).mesh == 2);
    assert(ChooseRenderWorkers(12, false, true).mesh == 3);
    assert(ChooseRenderWorkers(12, false, true).generation == 2);
    assert(ChooseRenderWorkers(12, false, true).uploadBytes == (8ull << 20));
    assert(ChooseRenderWorkers(4, false).decode == 0);
    assert(ChooseRenderWorkers(4, false).mesh == 1);
    assert(WorkerOverride("0", 4, 0, 32) == 0);
    assert(WorkerOverride("3bad", 4, 0, 32) == 4);
    assert(WorkerOverride("-1", 4, 0, 32) == 4);
    assert(MeshMaintenanceMs(80, 120) < MeshMaintenanceMs(16, 60));
    assert(CanUploadMesh(0, 100, 10, 0));
    assert(!CanUploadMesh(100, 1, 10, 1));
    assert(CanUploadMesh(4, 6, 10, 1));
    for (size_t threads : {0u, 1u, 2u, 4u, 8u}) {
        ThreadPool pool(threads);
        std::vector<std::atomic<unsigned>> counts(10000);
        for (int repeat = 0; repeat < 10; ++repeat)
            pool.ParallelFor(counts.size(), [&](size_t i) {
                ++counts[i];
            });
        for (auto& c : counts)
            assert(c == 10);
        if (threads) {
            std::promise<void> done;
            auto ready = done.get_future();
            pool.Submit([&] {
                pool.ParallelFor(100, [&](size_t i) {
                    ++counts[i];
                });
                done.set_value();
            });
            assert(ready.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        }
    }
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
    assert(pending == baseline && prefixComparisons < fullComparisons);
    std::cout << "65536 jobs, best 128: " << fullComparisons << " full-sort comparisons, "
              << prefixComparisons << " prefix comparisons; identical selected jobs\n";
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
    assert(order.size() == 10 && order[0] == 1 && order[4] == 0);
    std::cout << "worker policy, nested parallel loops, priorities, upload bounds passed\n";
    for (auto c : {2u, 4u, 8u, 16u, 32u}) {
        auto p = ChooseRenderWorkers(c, false);
        std::cout << c << " cores: " << p.mesh << " mesh, " << p.decode << " decode helpers, " << p.generation
                  << " generation, " << (p.uploadBytes >> 20) << " MiB\n";
    }
}
