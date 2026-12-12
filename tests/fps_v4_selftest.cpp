#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/renderer/chunk/MeshDemandView.hpp"
#include "client/systems/renderer/gpu/RecordCompaction.hpp"
#include "client/systems/renderer/gpu/FeedbackPoolPlan.hpp"
#include "util/ReusableObjectPool.hpp"
#include <cassert>
#include <chrono>
#include <iostream>
#include <random>
#include <set>
#include <utility>

using namespace perlin;
using namespace perlin::gpu;
using Pos = std::pair<int, int>;
static std::set<Pos> Brute(const MeshDemandView& v, const MeshDemandView& old) {
    std::set<Pos> result;
    for (int64_t z = std::max<int64_t>(INT32_MIN, int64_t(v.z) - v.radius - 2);
         z <= std::min<int64_t>(INT32_MAX, int64_t(v.z) + v.radius + 2); ++z)
        for (int64_t x = std::max<int64_t>(INT32_MIN, int64_t(v.x) - v.radius - 2);
             x <= std::min<int64_t>(INT32_MAX, int64_t(v.x) + v.radius + 2); ++x)
            if (v.Contains(int(x), int(z)) && !old.Contains(int(x), int(z)))
                result.emplace(x, z);
    return result;
}
static void Compare(const MeshDemandView& v, const MeshDemandView& old) {
    std::set<Pos> result;
    v.VisitEntering(old, [&](int x, int z) {
        assert(result.emplace(x, z).second);
    });
    assert(result == Brute(v, old));
}
struct Entry {
    uint32_t start, size;
};
struct Record {
    uint64_t vertex;
    uint32_t bucket, flags;
    bool operator==(const Record&) const = default;
};
struct Feedback {
    uint64_t serial;
    int format, source;
};
struct Object {
    size_t RetainedBytes() const {
        return 1024;
    }
};
int main() {
    std::mt19937 rng(20261202);
    for (int i = 0; i < 1600; ++i) {
        MeshDemandView a{int(rng() % 201) - 100, int(rng() % 201) - 100, int(rng() % 129)};
        MeshDemandView b{a.x + int(rng() % 21) - 10, a.z + int(rng() % 21) - 10, int(rng() % 129)};
        Compare(a, b);
    }
    Compare({INT32_MAX, INT32_MIN, 128}, {INT32_MAX - 8, INT32_MIN + 8, 8});
    Compare({INT32_MIN, INT32_MAX, 32}, {INT32_MIN + 10, INT32_MAX - 10, 16});
    const MeshDemandView high{0, 0, 128}, low{0, 0, 8}, empty{};
    auto pending = Brute(high, empty);
    const auto highCount = pending.size();
    std::erase_if(pending, [&](const Pos& p) {
        return !low.Contains(p.first, p.second);
    });
    const auto lowCount = pending.size();
    assert(pending == Brute(low, empty));
    high.VisitEntering(low, [&](int x, int z) {
        pending.emplace(x, z);
    });
    assert(pending == Brute(high, empty));
    for (int i = 0; i < 10000; ++i) {
        std::vector<Record> records, expected;
        std::vector<Entry> entries;
        for (int j = 0; j < 1 + int(rng() % 64); ++j) {
            records.resize(records.size() + rng() % 13, {~0ull, ~0u, ~0u});
            const uint32_t n = rng() % 20;
            entries.push_back({uint32_t(records.size()), n});
            for (uint32_t k = 0; k < n; ++k) {
                Record r{uint64_t(rng()), uint32_t(rng()), uint32_t(rng())};
                records.push_back(r);
                expected.push_back(r);
            }
        }
        std::vector<Entry*> order;
        for (auto& e : entries)
            order.push_back(&e);
        std::shuffle(order.begin(), order.end(), rng);
        const auto size = CompactRecordRanges(std::span(order), records);
        assert(size == expected.size());
        assert(std::equal(expected.begin(), expected.end(), records.begin()));
        uint32_t offset = 0;
        for (const auto& e : entries)
            if (e.size) {
                assert(e.start == offset);
                offset += e.size;
            }
    }
    assert(!ShouldCompactRecords(400, 10, false));
    assert(ShouldCompactRecords(400, 10, true));
    assert(ShouldCompactRecords(65536, 20000, false));
    assert(!ShouldCompactRecords(65536, 50000, false));
    std::vector<Feedback> slots;
    size_t peak = 0;
    for (uint64_t pass = 1; pass <= 10000; ++pass) {
        std::set<int> sources;
        for (int j = 0; j < 20; ++j) {
            int source = rng() % 32, format = source % 3;
            auto idx = FindFeedbackSlot(
                std::span<const Feedback>(slots), pass,
                [&](const Feedback& f) {
                    return f.format == format;
                },
                [&](const Feedback& f) {
                    return f.source == source;
                });
            if (idx == slots.size())
                slots.push_back({pass, format, source});
            else {
                assert(slots[idx].serial != pass || slots[idx].source == source);
                slots[idx] = {pass, format, source};
            }
            sources.insert(source);
            for (int s : sources)
                assert(std::count_if(slots.begin(), slots.end(), [&](const Feedback& f) {
                           return f.serial == pass && f.source == s;
                       }) == 1);
        }
        peak = std::max(peak, slots.size());
    }
    ReusableObjectPool<Object> pool(16, 16384);
    auto held = pool.Acquire();
    { auto idle = pool.Acquire(); }
    assert(pool.RetainedBytes() == 1024);
    pool.ClearIdle();
    assert(pool.RetainedBytes() == 0);
    held.reset();
    assert(pool.RetainedBytes() == 1024);
    pool.ClearIdle();
    assert(pool.RetainedBytes() == 0);
    std::cout
        << "1602 exact mesh-demand differences; 10000 record compactions; 200000 feedback assignments; idle pool checks passed\n"
        << "128 -> 8 -> 128: " << highCount << " -> " << lowCount << " -> " << pending.size()
        << " candidate columns; feedback pool peak " << peak << " slots\n";
}
