#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/renderer/gpu/PackFrameWork.hpp"
#include <cassert>
#include <cstdio>
#include <random>
using namespace perlin::gpu;
int main() {
    static_assert(!PackNeedsClear(false, false));
    static_assert(PackNeedsClear(false, true));
    static_assert(PackNeedsClear(true, false));
    static_assert(PackNeedsClear(true, true));
    struct Draw {
        unsigned kind, count;
    };
    std::array<std::vector<std::size_t>, 17> buckets;
    std::mt19937 rng(721);
    for (int trial = 0; trial < 500; ++trial) {
        std::vector<Draw> draws;
        for (unsigned n = rng() % 1000; n--;)
            draws.push_back({unsigned(rng() % 17), unsigned(rng() % 5)});
        BucketPackDraws(draws, buckets);
        for (unsigned kind = 0; kind < buckets.size(); ++kind) {
            std::vector<std::size_t> old;
            for (std::size_t i = 0; i < draws.size(); ++i)
                if (draws[i].kind == kind && draws[i].count)
                    old.push_back(i);
            assert(old == buckets[kind]);
        }
    }
    struct Transition {
        unsigned texture, to;
    };
    for (unsigned trial = 0; trial < 500; ++trial) {
        std::vector<Transition> reads, expected;
        for (unsigned j = 0; j < 64; ++j) {
            const unsigned tex = rng() % 12, state = rng() % 2;
            AppendPackRead(reads, tex, state);
            bool found = false;
            for (auto e : expected)
                found |= e.texture == tex && e.to == state;
            if (!found)
                expected.push_back({tex, state});
        }
        assert(expected.size() == reads.size());
        for (unsigned i = 0; i < reads.size(); ++i)
            assert(reads[i].texture == expected[i].texture && reads[i].to == expected[i].to);
    }
    struct Key {
        unsigned value = 0;
        explicit Key() = default;
        explicit Key(unsigned v) : value(v) {}
        bool operator==(const Key&) const = default;
    };
    PackRecent<Key, unsigned> explicitKey;
    explicitKey.put(Key{42}, 7);
    unsigned explicitValue = 0;
    assert(explicitKey.get(Key{42}, explicitValue) && explicitValue == 7);

    PackRecent<unsigned, unsigned> hot;
    for (unsigned i = 1; i <= 4; ++i)
        hot.put(i, i * 10);
    unsigned got = 0;
    assert(hot.get(1, got) && got == 10);
    hot.put(5, 50);
    assert(!hot.get(2, got)); // LRU eviction, not FIFO
    assert(hot.get(1, got) && got == 10);
    hot.put(1, 100);
    assert(hot.get(1, got) && got == 100);
    hot.clear();
    assert(!hot.get(1, got));
    // Randomized cache correctness: hits must always equal the exact reference value.
    for (unsigned i = 0; i < 50000; ++i) {
        const unsigned k = rng() % 13;
        if (hot.get(k, got))
            assert(got == k * 321);
        else
            hot.put(k, k * 321);
        if (i % 317 == 0)
            hot.clear();
    }
    PackUniformReuse<unsigned> reuse;
    std::array<float, 4> a{0.0f, 2.0f, 3.0f, 4.0f}, b{-0.0f, 2.0f, 3.0f, 4.0f};
    assert(!reuse.get(1, a, got));
    reuse.put(1, a, 123);
    assert(!reuse.get(1, b, got)); // signed zero has different bytes
    reuse.put(1, b, 456);
    assert(reuse.get(1, a, got) && got == 123);
    assert(reuse.get(1, b, got) && got == 456);
    assert(!reuse.get(2, a, got)); // never retain previous frame ring offsets
    reuse.put(2, a, 789);
    assert(reuse.get(2, a, got) && got == 789);
    reuse.clear();
    assert(!reuse.get(2, a, got));
    std::array<float, 257> oversized{};
    reuse.put(2, oversized, 999);
    assert(!reuse.get(2, oversized, got));
    // Compare conservative plane support against an exhaustive corner test.
    std::uniform_real_distribution<float> dist(-100.f, 100.f);
    for (unsigned i = 0; i < 50000; ++i) {
        std::array<float, 3> lo{}, hi{};
        std::array<double, 4> plane{};
        for (auto& v : plane)
            v = dist(rng);
        for (int j = 0; j < 3; ++j) {
            lo[j] = dist(rng);
            hi[j] = lo[j] + std::abs(dist(rng));
        }
        double maxCorner = -std::numeric_limits<double>::infinity();
        for (unsigned corner = 0; corner < 8; ++corner) {
            double value = plane[3];
            for (int j = 0; j < 3; ++j)
                value += plane[j] * ((corner & (1u << j)) ? hi[j] : lo[j]);
            maxCorner = std::max(maxCorner, value);
        }
        const bool culled = PackBoxOutside(plane, lo, hi);
        assert(!culled || maxCorner < 0.0);
        if (maxCorner < -1.0)
            assert(culled);
    }
    assert(!PackBoxOutside({1, 0, 0, 0}, {-2, 0, 0}, {0, 1, 1}));
    assert(!PackBoxOutside({std::numeric_limits<double>::quiet_NaN(), 0, 0, 0}, {-2, 0, 0}, {-1, 1, 1}));
    std::puts(
        "pack frame work selftest ok (500 randomized draw lists and 500 transition lists, 50000 cache lookups)");
}
