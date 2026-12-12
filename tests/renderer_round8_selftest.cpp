#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/renderer/gpu/ActiveTerrainBuckets.hpp"
#include "client/systems/renderer/gpu/ArenaMaintenancePolicy.hpp"
#include "client/systems/renderer/gpu/QueueOverlapPolicy.hpp"
#include "client/systems/renderer/gpu/TerrainCrossover.hpp"
#include "util/ThreadPool.hpp"
#include <cassert>
#include <future>
#include <iostream>
#include <random>
#include <vector>
using namespace perlin::gpu;

static void timing() {
    for (bool baseline : {false, true})
        for (unsigned scenario = 0; scenario < 6; ++scenario) {
            TerrainCrossover t;
            TerrainTimingKey key{};
            key.sections = 500;
            std::vector<TerrainTiming> delayed;
            unsigned accepted = 0;
            for (unsigned frame = 0; frame < 80; ++frame) {
                const bool cpu = t.Select(key, true, baseline);
                if (const auto s = t.Sample()) {
                    const bool alternate = cpu != baseline;
                    const bool faster = scenario == 0 || (scenario == 1 && s.index < 4);
                    const double ms = alternate ? (faster ? 3. : scenario == 2 ? 4.8 : 6.) : 5.;
                    const double cpuMs = scenario == 4 && alternate ? 8. : 1.;
                    delayed.push_back({s, cpuMs, scenario == 3 && s.index == 4 ? -1. : ms});
                }
                if (scenario == 5 && frame == 33) {
                    ++key.meshEpoch;
                }
                if (frame % 5 == 0 && !delayed.empty()) {
                    const auto sample = delayed.back();
                    delayed.pop_back();
                    if (t.Observe(sample))
                        ++accepted;
                    assert(!t.Observe(sample));
                }
            }
            while (!delayed.empty()) {
                if (t.Observe(delayed.back()))
                    ++accepted;
                delayed.pop_back();
            }
            if (scenario != 3 && scenario != 5) {
                assert(accepted == 1);
                assert(t.ChoiceCpu() == (scenario == 0 ? !baseline : baseline));
            } else if (scenario == 3)
                assert(accepted == 0);
            assert(t.Select(key, false, baseline) == baseline);
            assert(!t.Sample());
        }
    // Delayed samples from an invalidated trial cannot affect a new trial.
    TerrainCrossover t;
    TerrainTimingKey key{};
    TerrainTimingSample stale;
    for (int i = 0; i < 24; ++i) {
        t.Select(key, true, false);
        if (t.Sample())
            stale = t.Sample();
    }
    assert(stale);
    ++key.meshEpoch;
    t.Select(key, true, false);
    assert(!t.Observe({stale, 1, 1}));
    std::cout << "12 timing scenarios plus stale and duplicate readback checks passed\n";
}

static void buckets() {
    std::mt19937 rng(2147);
    std::array<std::vector<uint32_t>, 3> active;
    uint64_t visits = 0, oldVisits = 0;
    for (unsigned trial = 0; trial < 10000; ++trial) {
        std::vector<uint32_t> needs((rng() % 80) * 3), caps(needs.size());
        for (size_t b = 0; b < needs.size(); ++b) {
            needs[b] = rng() % 4 ? 0 : rng() % 2048;
            caps[b] = needs[b] ? needs[b] + 64 : (rng() % 2 ? 0 : 256);
        }
        BuildActiveTerrainBuckets(needs, caps, active);
        for (unsigned layer = 0; layer < 3; ++layer) {
            std::vector<uint32_t> expected;
            for (uint32_t b = layer; b < needs.size(); b += 3)
                if (needs[b] && caps[b])
                    expected.push_back(b);
            assert(active[layer] == expected);
            visits += active[layer].size();
            oldVisits += needs.size() / 3;
        }
    }
    std::cout << "10000 material bucket layouts: " << oldVisits << " -> " << visits << " draw-loop visits\n";
}

static void workers() {
    perlin::ThreadPool pool(1);
    std::promise<void> ready, start;
    auto gate = start.get_future();
    pool.Submit([&] {
        ready.set_value();
        gate.wait();
    });
    ready.get_future().wait();
    std::vector<int> order;
    std::array<perlin::ThreadPool::Job, 8> batch;
    for (int i = 0; i < 8; ++i)
        batch[i] = {[&, i] {
                        order.push_back(i);
                    },
                    i % 2 == 1};
    pool.SubmitBatch(batch);
    start.set_value();
    pool.Stop();
    assert((order == std::vector<int>{1, 3, 5, 7, 0, 2, 4, 6}));
    perlin::ThreadPool many(4);
    std::atomic<int> count{0};
    for (int j = 0; j < 4000; ++j) {
        std::array<perlin::ThreadPool::Job, 4> work;
        for (auto& item : work)
            item = {[&] {
                        count.fetch_add(1);
                    },
                    j % 2 == 0};
        many.SubmitBatch(work);
    }
    many.Stop();
    assert(count == 16000);
    std::cout << "16000 batched jobs executed once; urgent FIFO checked\n";
}
int main() {
    timing();
    buckets();
    workers();
    for (uint64_t b : {100ull, 10000000ull, 18446744073709551615ull}) {
        assert(!TerrainMemoryPressure(false, true, b, b - b / 10 - 1));
        assert(TerrainMemoryPressure(false, true, b, b - b / 10));
        assert(TerrainMemoryPressure(true, true, b, b - b / 5));
        assert(!TerrainMemoryPressure(true, true, b, b - b / 5 - 1));
    }
    assert(!TerrainMemoryPressure(true, false, 100, 100));
    assert(TerrainIdleFrames(false, false, 3) == 600);
    assert(TerrainIdleFrames(false, true, 3) == 8);
    assert(TerrainIdleFrames(true, false, 10) == 12);
    for (unsigned i = 0; i < 64; ++i) {
        const bool a = i & 1, b = i & 2, c = i & 4, d = i & 8, e = i & 16, f = i & 32;
        assert(OverlapGraphicsPrefix(a, b, c, d ? 64 : 63, e ? 8192 : 8191, f) ==
               (a && !b && !c && (d || (e && f))));
    }
    std::cout << "pressure hysteresis and 64 overlap policy combinations passed\n";
}
