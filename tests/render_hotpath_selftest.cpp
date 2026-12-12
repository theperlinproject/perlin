#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/gfx/FrustumPlanes.hpp"
#include "client/systems/gfx/QuadIndices.hpp"
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <vector>

using namespace perlin;
using Clock = std::chrono::steady_clock;
struct Box {
    float x0, y0, z0, x1, y1, z1;
};
// Exact original Frustum::Test, including unordered plane handling.
static int OriginalTest(const float (&planes)[6][4], const Box& b) {
    int result = 0;
    for (const auto& p : planes) {
        const float maxDistance = p[0] * (p[0] >= 0 ? b.x1 : b.x0) + p[1] * (p[1] >= 0 ? b.y1 : b.y0) +
                                  p[2] * (p[2] >= 0 ? b.z1 : b.z0) + p[3];
        if (maxDistance < 0)
            return -1;
        const float minDistance = p[0] * (p[0] >= 0 ? b.x0 : b.x1) + p[1] * (p[1] >= 0 ? b.y0 : b.y1) +
                                  p[2] * (p[2] >= 0 ? b.z0 : b.z1) + p[3];
        if (minDistance < 0)
            result = 1;
    }
    return result;
}
static void Compare(const float (&p)[6][4], const Box& b, const Box& sec) {
    const int old = OriginalTest(p, b);
    const unsigned mask = FrustumPlaneMask(p, b.x0, b.y0, b.z0, b.x1, b.y1, b.z1);
    assert((old == -1) == (mask == kFrustumOutside));
    assert((old == 0) == (mask == 0));
    if (old == -1)
        return;
    const bool expected = old == 0 || FrustumVisible(p, sec.x0, sec.y0, sec.z0, sec.x1, sec.y1, sec.z1);
    const bool actual = FrustumSectionVisible(p, mask, b.x0, b.y0, b.y1, b.z0, sec.y0, sec.y1, b.x1, b.z1);
    assert(expected == actual);
}
static void TestHierarchy() {
    std::mt19937 rng(387367);
    size_t inside = 0, partial = 0, outside = 0, tests = 0;
    for (int i = 0; i < 150000; ++i) {
        const float scale = i % 17 == 0 ? 32768.0f : 1.0f;
        const float x = float(int(rng() % 1600) - 800) * scale, z = float(int(rng() % 1600) - 800) * scale;
        const float y = float(int(rng() % 160) - 64), height = float(1 + rng() % 320);
        const Box b{x, y, z, x + 16, y + height, z + 16};
        float p[6][4];
        for (auto& plane : p) {
            for (int k = 0; k < 3; ++k)
                plane[k] = float(int(rng() % 65) - 32) / 32;
            // Move planes around the box, producing plenty of partially visible parents.
            const float dx = (b.x0 + b.x1) * .5f, dy = (b.y0 + b.y1) * .5f, dz = (b.z0 + b.z1) * .5f;
            plane[3] = -(plane[0] * dx + plane[1] * dy + plane[2] * dz) + float(int(rng() % 400) - 100);
        }
        if (i % 13 == 0)
            p[0][1] = std::numeric_limits<float>::quiet_NaN();
        if (i % 19 == 0) {
            p[1][0] = 0;
            p[1][1] = 0;
            p[1][2] = 0;
            p[1][3] = 0;
        }
        const int r = OriginalTest(p, b);
        if (r == 0)
            ++inside;
        else if (r == 1)
            ++partial;
        else
            ++outside;
        for (int sy = 0; sy < 12; ++sy) {
            // Real chunk section bounds may protrude beyond minY and maxY.
            const float lo = y - 16 + height * float(sy) / 10;
            Compare(p, b, {x, lo, z, x + 16, lo + 16, z + 16});
            ++tests;
        }
    }
    std::cout << tests << " hierarchy comparisons: identical results; parents inside=" << inside
              << " partial=" << partial << " outside=" << outside << '\n';
}

static void TestIndices() {
    std::vector<uint32_t> reference, incremental;
    std::mt19937 rng(19);
    for (uint32_t q = 0; q < 100000; ++q) {
        for (uint32_t offset : {0u, 1u, 2u, 0u, 2u, 3u})
            reference.push_back(q * 4 + offset);
    }
    std::vector<uint8_t> unaligned(reference.size() * 4 + 1);
    WriteQuadIndices(unaligned.data() + 1, 0, 100000);
    assert(std::memcmp(unaligned.data() + 1, reference.data(), reference.size() * 4) == 0);
    for (int i = 0; i < 500; ++i) {
        const uint32_t quads = 1 + rng() % 100000;
        GrowQuadIndices(incremental, quads * 6);
        assert(incremental.size() >= quads * 6);
        assert(std::equal(reference.begin(), reference.begin() + quads * 6, incremental.begin()));
    }
    std::cout << "100000 canonical quads and 500 variable-size fallback requests: byte-identical indices\n";
}

static void BenchmarkHierarchy() {
    // Six inward-facing planes, a tilted view volume, full-height columns,
    // and boxes at the edges. Benchmark the combined parent+child path.
    const float p[6][4] = {{1, 0, 0, 500},    {-1, 0, 0, 500},  {0, 1, .1f, 25},
                           {0, -1, .1f, 160}, {.5f, 0, 1, 400}, {-.5f, 0, -1, 400}};
    std::vector<Box> boxes;
    for (int x = -640; x < 640; x += 16)
        for (int z = -640; z < 640; z += 16)
            boxes.push_back({float(x), -60, float(z), float(x + 16), 300, float(z + 16)});
    const auto bench = [&](bool masked) {
        uint64_t visible = 0;
        auto start = Clock::now();
        for (int repeat = 0; repeat < 200; ++repeat)
            for (const auto& b : boxes) {
                if (masked) {
                    const unsigned mask = FrustumPlaneMask(p, b.x0, b.y0, b.z0, b.x1, b.y1, b.z1);
                    if (mask == kFrustumOutside)
                        continue;
                    for (int y = -64; y < 320; y += 16)
                        visible += FrustumSectionVisible(p, mask, b.x0, b.y0, b.y1, b.z0, float(y),
                                                         float(y + 16), b.x1, b.z1);
                } else {
                    const int state = OriginalTest(p, b);
                    if (state == -1)
                        continue;
                    for (int y = -64; y < 320; y += 16)
                        visible +=
                            state == 0 || FrustumVisible(p, b.x0, float(y), b.z0, b.x1, float(y + 16), b.z1);
                }
            }
        return std::pair{std::chrono::duration<double, std::milli>(Clock::now() - start).count(), visible};
    };
    auto a = bench(false), b = bench(true);
    assert(a.second == b.second);
    std::cout << "Synthetic hierarchy benchmark: " << a.first << " ms original, " << b.first
              << " ms masked; checksum " << a.second << '\n';
}
int main() {
    TestHierarchy();
    TestIndices();
    BenchmarkHierarchy();
}
