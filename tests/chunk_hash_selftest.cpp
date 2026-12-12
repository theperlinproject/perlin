#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/level/Level.hpp"
#include <cassert>
#include <array>
#include <cstdio>
#include <random>
#include <unordered_set>
#include <algorithm>
using namespace perlin;
int main() {
    constexpr size_t buckets = 65536;
    std::array<uint32_t, buckets> mixed{}, packed{};
    std::unordered_set<ChunkPos, ChunkPosHash> set;
    for (int z = -128; z < 128; ++z)
        for (int x = -128; x < 128; ++x) {
            const ChunkPos p{x, z};
            const uint64_t old = (uint64_t(uint32_t(x)) << 32) | uint32_t(z);
            ++packed[old & (buckets - 1)];
            ++mixed[ChunkPosHash{}(p) & (buckets - 1)];
            assert(set.insert(p).second);
        }
    for (int z = -128; z < 128; ++z)
        for (int x = -128; x < 128; ++x)
            assert(set.contains({x, z}));
    assert(set.size() == buckets);
    const auto used = [](const auto& a) {
        return std::count_if(a.begin(), a.end(), [](auto v) {
            return v != 0;
        });
    };
    const auto peak = [](const auto& a) {
        return *std::max_element(a.begin(), a.end());
    };
    assert(used(mixed) > 38000 && peak(mixed) < 16);
    std::printf(
        "65536 columns, 65536 power-of-two buckets: packed %zu occupied, max chain %u; mixed %zu occupied, max chain %u\n",
        size_t(used(packed)), peak(packed), size_t(used(mixed)), peak(mixed));
}
