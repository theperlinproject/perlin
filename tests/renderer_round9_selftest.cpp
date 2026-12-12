#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/renderer/gpu/TerrainCrossover.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"
#include "client/systems/renderer/gpu/ArenaMaintenancePolicy.hpp"
#include "util/ThreadPool.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <iostream>
#include <future>
#include <random>
#include <vector>
using namespace perlin::gpu;

static void calibrate(TerrainCrossover& t, const TerrainTimingKey& key, bool baseline, bool altWins) {
    unsigned accepted = 0;
    for (unsigned frame = 0; frame < 60; ++frame) {
        const bool cpu = t.Select(key, true, baseline);
        if (auto s = t.Sample()) {
            // A future readback index that has not yet been issued must be rejected.
            if (s.index == 0)
                assert(!t.Observe({{s.generation, 7}, 1, 1}));
            const bool alternate = cpu != baseline;
            const double time = alternate == altWins ? 2.0 : 4.0;
            accepted += t.Observe({s, 1.0, time});
        }
    }
    assert(accepted == 1);
    assert(t.ChoiceCpu() == (altWins ? !baseline : baseline));
}
static void timing() {
    for (bool baseline : {false, true}) {
        TerrainCrossover t;
        TerrainTimingKey key{};
        key.sections = 500;
        key.width = 1920;
        key.height = 1080;
        calibrate(t, key, baseline, true);
        for (int n = 0; n < 300; ++n) {
            key.camera[0] += 0.1f;
            ++key.meshEpoch;
            assert(t.Select(key, true, baseline) == !baseline && !t.Sample());
        }
        assert(t.Select(key, false, baseline) == baseline);
        assert(t.Select(key, true, baseline) == !baseline);
        auto other = key;
        other.width = 1280;
        assert(t.Select(other, true, baseline) == baseline);
        other = key;
        other.sections = 700;
        assert(t.Select(other, true, baseline) == baseline);
        other = key;
        other.rgss = !key.rgss;
        assert(t.Select(other, true, baseline) == baseline);
        for (int n = 0; n < 1000; ++n) {
            key.camera[0] += 1.0f;
            t.Select(key, true, baseline);
        }
        assert(t.Select(key, true, baseline) == baseline);
        calibrate(t, key, baseline, true);
        t.Reset();
        assert(t.Select(key, true, baseline) == baseline);
    }
}
static void uploads() {
    using Bucket = std::array<uint32_t, 2>;
    std::mt19937 random(9281);
    std::vector<Bucket> previous, device;
    uint64_t baseline = 0, actual = 0;
    for (unsigned trial = 0; trial < 20000; ++trial) {
        auto current = previous;
        if (trial % 9 == 0)
            current.resize(random() % 512);
        for (unsigned i = 0; i < 5 && !current.empty(); ++i) {
            const size_t index = random() % current.size();
            current[index] = {static_cast<uint32_t>(random()), static_cast<uint32_t>(random())};
        }
        if (trial % 127 == 0) {
            previous.clear();
            device.clear();
        }
        device.resize(current.size(), {~0u, ~0u});
        baseline += current.size() * sizeof(Bucket);
        submission::DirtySpans(std::span<const Bucket>(current), std::span<const Bucket>(previous), 8,
                               [&](size_t first, size_t count) {
                                   assert(count && first + count <= current.size());
                                   std::copy_n(current.begin() + first, count, device.begin() + first);
                                   actual += count * sizeof(Bucket);
                               });
        assert(device == current);
        previous = current;
    }
    std::cout << "20000 material metadata updates: " << baseline << " -> " << actual << " bytes\n";
}
static void residency() {
    for (size_t count = 1; count <= 64; ++count)
        for (unsigned flags = 0; flags < 16; ++flags) {
            const bool unused = flags & 1, trim = flags & 2;
            const bool pressure = flags & 4, retiring = flags & 8;
            const bool reclaim = TerrainPageReclaimable(unused, count, trim, pressure, retiring);
            if (!unused)
                assert(!reclaim);
            else if (trim || pressure || retiring || count > 1)
                assert(reclaim);
            else
                assert(!reclaim);
        }
    assert(TerrainIdleFrames(false, true, 3) == 8);
    assert(TerrainIdleFrames(false, true, 12) == 14);
    assert(TerrainIdleFrames(false, false, 3) == 600);
}
static void workers() {
    perlin::ThreadPool pool(4);
    for (unsigned round = 0; round < 200; ++round) {
        std::array<std::atomic<unsigned>, 257> visits{};
        pool.ParallelFor(visits.size(), [&](size_t i) {
            ++visits[i];
        });
        for (const auto& v : visits)
            assert(v.load() == 1);
    }
    std::promise<void> done;
    pool.Submit([&] {
        unsigned sum = 0;
        pool.ParallelFor(100, [&](size_t) {
            ++sum;
        });
        assert(sum == 100);
        done.set_value();
    });
    done.get_future().wait();
}
int main() {
    timing();
    uploads();
    residency();
    workers();
    std::cout << "renderer_round9_selftest: ok\n";
}
