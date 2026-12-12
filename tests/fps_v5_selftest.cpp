#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/renderer/gpu/ArenaEvacuation.hpp"
#include "client/systems/renderer/gpu/RecentSkinJobs.hpp"
#include "client/systems/renderer/gpu/InstanceCoalescing.hpp"
#include "client/systems/renderer/RangeAllocator.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>

using namespace perlin;
using namespace perlin::gpu;
int main() {
    std::mt19937 rng(20261202);
    unsigned successes = 0, failures = 0;
    for (int trial = 0; trial < 20000; ++trial) {
        const uint32_t cap = 256;
        std::array<RangeAllocator, 3> pages{RangeAllocator(cap), RangeAllocator(cap), RangeAllocator(cap)};
        std::array<std::array<uint32_t, cap>, 3> data{};
        // Allocate and free random destinations to create fragmented free spans.
        for (size_t p = 0; p < pages.size(); ++p) {
            std::vector<ArenaAllocation> occupied;
            for (int j = 0; j < 20; ++j) {
                uint32_t off, n = (1 + rng() % 8) * 4;
                if (pages[p].Alloc(n, off)) {
                    occupied.push_back({off, n});
                    std::fill_n(data[p].begin() + off, n, 0xabc123u);
                }
            }
            for (auto& a : occupied)
                if (rng() % 2) {
                    pages[p].Free(a.offset, a.count);
                    std::fill_n(data[p].begin() + a.offset, a.count, 0u);
                }
        }
        std::vector<ArenaAllocation> allocs;
        std::vector<uint32_t> source;
        for (size_t i = 0; i < 1 + rng() % 18; ++i) {
            uint32_t n = (1 + rng() % 8) * 4;
            allocs.push_back({uint32_t(source.size()), n});
            for (uint32_t j = 0; j < n; ++j)
                source.push_back(uint32_t(1 + rng() % 0xffffu));
        }
        std::sort(allocs.begin(), allocs.end(), [](auto a, auto b) {
            return a.count > b.count;
        });
        const auto previous = pages;
        const auto original = data;
        std::vector<ArenaMove> moves;
        const std::array<size_t, 3> candidates{0, 1, 2};
        const uint32_t limit = trial % 5 == 0 ? 192u : cap;
        bool ok = PlanArenaEvacuation(
            allocs, candidates, limit, moves,
            [&](size_t p, uint32_t n) {
                return pages[p].BestFitSize(n);
            },
            [&](size_t p, uint32_t n, uint32_t& off) {
                return pages[p].Alloc(n, off);
            },
            [&](size_t p, uint32_t off, uint32_t n) {
                pages[p].Free(off, n);
            });
        if (ok) {
            ++successes;
            assert(moves.size() == allocs.size());
            for (size_t i = 0; i < moves.size(); ++i) {
                auto m = moves[i];
                assert(m.from == allocs[i].offset && m.count == allocs[i].count && m.to + m.count <= limit);
                for (uint32_t j = 0; j < m.count; ++j) {
                    assert(data[m.page][m.to + j] == 0);
                    data[m.page][m.to + j] = source[m.from + j];
                }
                for (uint32_t q = 0; q <= m.count / 4; ++q)
                    assert(RelocatedIndex(m.from / 4 * 6 + q * 6, m.from, m.to) == m.to / 4 * 6 + q * 6);
            }
            for (auto m : moves)
                assert(std::equal(source.begin() + m.from, source.begin() + m.from + m.count,
                                  data[m.page].begin() + m.to));
            for (size_t p = 0; p < data.size(); ++p)
                for (size_t j = 0; j < cap; ++j)
                    if (original[p][j])
                        assert(data[p][j] == original[p][j]);
        } else {
            ++failures;
            assert(moves.empty());
            auto before = previous;
            for (size_t p = 0; p < pages.size(); ++p) {
                assert(before[p].FreeTotal() == pages[p].FreeTotal());
                for (;;) {
                    uint32_t a = 0, b = 0;
                    bool aa = before[p].Alloc(4, a), bb = pages[p].Alloc(4, b);
                    assert(aa == bb);
                    if (!aa)
                        break;
                    assert(a == b);
                }
            }
        }
    }
    assert(successes && failures);
    RecentSkinJobs cache;
    cache.Reset(1);
    for (uint32_t i = 0; i < 4; ++i)
        cache.Touch(i);
    assert(cache.Find(4, [](uint32_t i) {
        return i == 0;
    }) == 0);
    cache.Touch(4);
    assert(cache.Find(5, [](uint32_t i) {
        return i == 1;
    }) == RecentSkinJobs::missing);
    assert(cache.Find(5, [](uint32_t i) {
        return i == 0;
    }) == 0);
    cache.Reset(2);
    assert(cache.Find(5, [](uint32_t) {
        return true;
    }) == RecentSkinJobs::missing);
    // Repeated, interleaved exact model/pose inputs: compare cached result
    // against full evaluation and verify no cross-frame reuse.
    uint32_t dispatches = 0, hits = 0;
    std::array<RecentSkinJobs, 16> models{};
    for (uint64_t frame = 1; frame <= 100; ++frame) {
        std::vector<std::array<uint32_t, 2>> jobs;
        for (uint32_t i = 0; i < 1000; ++i) {
            const uint32_t model = i % 16, pose = (i / 16) % 4;
            auto& c = models[model];
            c.Reset(frame);
            const std::array<uint32_t, 2> target{model, pose};
            auto match = c.Find(jobs.size(), [&](uint32_t j) {
                return jobs[j] == target;
            });
            if (match == RecentSkinJobs::missing) {
                c.Touch(uint32_t(jobs.size()));
                jobs.push_back(target);
                ++dispatches;
            } else {
                assert(jobs[match] == target);
                ++hits;
            }
        }
    }
    assert(dispatches == 6400 && hits == 93600);
    uint32_t low = 0;
    for (int i = 0; i < 239; ++i)
        assert(!BufferShrinkDue(64ull << 20, 1ull << 20, 0, 4ull << 20, low));
    assert(BufferShrinkDue(64ull << 20, 1ull << 20, 0, 4ull << 20, low));
    for (int i = 0; i < 239; ++i)
        assert(!BufferShrinkDue(64ull << 20, 1ull << 20, 0, 4ull << 20, low));
    assert(!BufferShrinkDue(64ull << 20, 32ull << 20, 0, 4ull << 20, low) && low == 0);
    assert(!BufferShrinkDue(64ull << 20, 0, 128ull << 20, 4ull << 20, low) && low == 0);
    struct Draw {
        bool cullable;
        float bounds[4];
    };
    Draw a{true, {1, 2, 3, 4}}, b = a;
    assert(SameInstanceCull(a, b));
    b.bounds[3] = 3;
    assert(!SameInstanceCull(a, b));
    b.cullable = false;
    assert(!SameInstanceCull(a, b));
    a.cullable = false;
    assert(SameInstanceCull(a, b));
    std::cout << "20000 randomized arena plans (" << successes << " committed, " << failures
              << " rolled back); 100000 interleaved pose lookups (" << hits
              << " exact reuse hits); shrink hysteresis and identical cull bounds passed\n";
}
