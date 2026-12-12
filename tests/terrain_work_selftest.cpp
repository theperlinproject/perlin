#include "client/systems/gfx/GreedyRectangles.hpp"
#include "client/systems/renderer/gpu/TerrainVertexPacking.hpp"
#include "client/systems/renderer/gpu/TerrainWorkPolicy.hpp"
#include "client/systems/renderer/gpu/TerrainIndexPattern.hpp"
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
using namespace perlin;
using namespace perlin::gpu;
int main() {
    std::mt19937 random(8675309);
    unsigned long long baseline = 0, optimized = 0;
    unsigned improved = 0;
    for (int trial = 0; trial < 20000; ++trial) {
        std::array<uint16_t, 16> cells{};
        std::array<int, 256> material{};
        for (int i = 0; i < 256; ++i) {
            if (random() % 100 < unsigned(35 + trial % 65))
                cells[i / 16] |= uint16_t(1u << (i % 16));
            material[i] = (trial % 3 == 0) ? int(random() % 3) : (trial % 3 == 1 ? i / 64 : 0);
        }
        auto same = [&](int a, int b, int, int) {
            return material[a] == material[b];
        };
        const auto old = mesh::GreedyRectangles(cells, same, false);
        const auto next = mesh::GreedyRectangles(cells, same, true);
        if (next.count > old.count)
            return 1;
        auto pending = cells;
        for (unsigned i = 0; i < next.count; ++i) {
            const auto r = next.rectangles[i];
            const int x = r.cell % 16, y = r.cell / 16;
            if (!r.width || !r.height || x + r.width > 16 || y + r.height > 16)
                return 2;
            for (int dy = 0; dy < r.height; ++dy)
                for (int dx = 0; dx < r.width; ++dx) {
                    const unsigned bit = 1u << (x + dx);
                    if (!(pending[y + dy] & bit) || !same(r.cell, (y + dy) * 16 + x + dx, dx, dy))
                        return 3;
                    pending[y + dy] &= static_cast<uint16_t>(~bit);
                }
        }
        for (auto r : pending)
            if (r)
                return 4;
        baseline += old.count;
        optimized += next.count;
        improved += next.count < old.count;
    }
    if (!improved)
        return 5;
    std::printf("20000 face grids: %llu -> %llu rectangles, improved %u grids\n", baseline, optimized,
                improved);
    for (unsigned h = 0; h < 65536; ++h) {
        const int e = (h >> 10) & 31, frac = h & 1023;
        if (e == 31)
            continue;
        float f = e == 0 ? std::ldexp(float(frac), -24) : std::ldexp(float(1024 + frac), e - 25);
        if (h & 0x8000)
            f = -f;
        uint16_t result = 0;
        if (!ExactHalf(f, result) || result != h)
            return 6;
    }
    Vertex v{};
    v.x = 123.75f;
    v.y = -3.f;
    v.z = 17.f;
    v.rgba = 0x12345678u;
    v.u = 1.25f;
    v.v = 16.f;
    v.light = 0x10203040u;
    std::array<uint8_t, 24> bytes{};
    if (!HalfUv(v))
        return 7;
    PackHalfUv(v, bytes.data());
    uint16_t uv[2];
    uint32_t light;
    std::memcpy(uv, bytes.data() + 16, 4);
    std::memcpy(&light, bytes.data() + 20, 4);
    if (std::memcmp(&v, bytes.data(), 16) || uv[0] != 0x3d00 || uv[1] != 0x4c00 || light != v.light)
        return 8;
    for (float x : {.1f, 65536.f, std::numeric_limits<float>::infinity(),
                    std::numeric_limits<float>::quiet_NaN(), 0x1p-25f}) {
        uint16_t h = 0;
        if (ExactHalf(x, h))
            return 9;
    }
    v.u = 0x1p-24f;
    if (HalfUv(v))
        return 10;
    if (TerrainOcclusionWorthwhile(true, false, 239999, 1280, 720))
        return 11;
    if (!TerrainOcclusionWorthwhile(true, false, 307200, 1280, 720))
        return 12;
    if (!TerrainOcclusionWorthwhile(true, true, 240000, 1280, 720))
        return 13;
    if (TerrainOcclusionWorthwhile(true, true, 200000, 1280, 720))
        return 14;
    if (TerrainOcclusionWorthwhile(false, true, 5000000, 0, 720))
        return 15;
    std::puts(
        "63488 finite binary16 encodings, exact packed offsets, fallback and occlusion hysteresis passed");
    constexpr unsigned corners[] = {0, 1, 2, 0, 2, 3};
    for (unsigned trial = 0; trial < 20000; ++trial) {
        uint32_t first = (random() % 1000000) * 6u;
        uint32_t total = 0, commands = 0;
        const uint32_t runs = 1u + random() % 4;
        for (uint32_t run = 0; run < runs; ++run) {
            uint32_t count = (1u + random() % 100000) * 6u;
            total += count;
            const uint32_t expected = LocalRunCount(count);
            uint32_t emitted = 0;
            while (count) {
                const uint32_t n = LocalRunLength(count), base = LocalVertexBase(first);
                if (n % 6 || n > kLocalIndexCount || base % 4)
                    return 16;
                // Check both end quads, and a random interior quad.
                for (uint32_t q : {0u, n / 6 - 1, uint32_t(random() % (n / 6))}) {
                    for (unsigned corner : corners) {
                        const uint32_t local = q * 4 + corner;
                        if (local >= 65535 || base + uint16_t(local) != (first / 6 + q) * 4 + corner)
                            return 17;
                    }
                }
                first += n;
                count -= n;
                ++emitted;
            }
            if (emitted != expected)
                return 18;
            commands += emitted;
            first += (random() % 16) * 6;
        }
        if (commands > LocalRunBound(total, runs))
            return 19;
    }
    std::puts("20000 randomized local index partitions: exact vertices and bucket bounds passed");
}
