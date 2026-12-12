#include "client/systems/renderer/gpu/CullWorkPolicy.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x);                                             \
            std::abort();                                                                                    \
        }                                                                                                    \
    } while (0)
using namespace perlin::gpu;
int main() {
    CHECK(!ForceGpuCull(nullptr));
    CHECK(!ForceGpuCull(""));
    CHECK(!ForceGpuCull("0"));
    CHECK(ForceGpuCull("1"));
    CHECK(PreferCpuCull(256, CpuTerrainLimit(false), false));
    CHECK(!PreferCpuCull(257, CpuTerrainLimit(false), false));
    CHECK(PreferCpuCull(384, CpuTerrainLimit(true), false));
    CHECK(!PreferCpuCull(385, CpuTerrainLimit(true), false));
    CHECK(!PreferCpuCull(0, CpuTerrainLimit(true), true));
    CHECK(PreferCpuCull(512, kCpuEntityDraws, false));
    CHECK(!PreferCpuCull(513, kCpuEntityDraws, false));
    float planes[6][4] = {{1, 0, 0, 1},  {-1, 0, 0, 1}, {0, 1, 0, 1},
                          {0, -1, 0, 1}, {0, 0, 1, 1},  {0, 0, -1, 1}};
    float sphere[4] = {2, 0, 0, 1};
    CHECK(!SphereOutside(planes, sphere));
    sphere[0] = 2.001f;
    CHECK(SphereOutside(planes, sphere));
    sphere[3] = -1;
    CHECK(!SphereOutside(planes, sphere));
    sphere[3] = std::numeric_limits<float>::infinity();
    CHECK(!SphereOutside(planes, sphere));
    std::mt19937 rng(390125u);
    std::uniform_real_distribution<float> coord(-30000000.f, 30000000.f), normal(-1.f, 1.f), rad(0, 100.f);
    unsigned rejected = 0;
    for (int trial = 0; trial < 500000; ++trial) {
        for (auto& p : planes) {
            for (int i = 0; i < 3; ++i)
                p[i] = normal(rng);
            p[3] = coord(rng);
        }
        for (int i = 0; i < 3; ++i)
            sphere[i] = coord(rng);
        sphere[3] = rad(rng);
        // Include near-boundary cases with severe cancellation at world limits.
        if (trial % 2) {
            for (auto& p : planes)
                p[3] =
                    -(p[0] * sphere[0] + p[1] * sphere[1] + p[2] * sphere[2]) - sphere[3] + normal(rng) * 8;
        }
        const bool outside = SphereOutside(planes, sphere);
        bool shaderOutside = false;
        for (const auto& p : planes) {
            const float distance = p[0] * sphere[0] + p[1] * sphere[1] + p[2] * sphere[2] + p[3];
            shaderOutside |= distance < -sphere[3];
        }
        CHECK(!outside || shaderOutside);
        rejected += outside;
    }
    CHECK(rejected > 100000);
    std::printf(
        "500000 sphere/frustum comparisons, %u conservative rejections; CPU crossover and force-GPU tests passed\n",
        rejected);
}
