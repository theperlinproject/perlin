#include "client/systems/renderer/gpu/terrain/TerrainPlan.hpp"
#include "client/systems/renderer/gpu/terrain/CullWorkPolicy.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <random>

using namespace perlin::gpu;
TEST(CullWorkPolicy, PlansTheWork) {
    constexpr TerrainWork work{400, false, false, true, true, false};
    static_assert(planTerrain({true, true}, work).preferred == TerrainPath::CompactCount);
    static_assert(planTerrain({false, true}, work).preferred == TerrainPath::FixedSlots);
    static_assert(planTerrain({false, true}, work).measure);
    static_assert(!planTerrain({false, false}, work).measure);
    static_assert(!planTerrain({true, true}, {400, true, false, true, true, false}).measure);
    static_assert(!planTerrain({true, true}, {400, false, false, true, false, false}).measure);
    static_assert(!planTerrain({true, true}, {80, false, false, true, true, true}).baselineCpu);
    static_assert(planTerrain({true, true}, {80, false, false, true, true, false}).baselineCpu);
    EXPECT_FALSE(ForceGpuCull(nullptr));
    EXPECT_FALSE(ForceGpuCull(""));
    EXPECT_FALSE(ForceGpuCull("0"));
    EXPECT_TRUE(ForceGpuCull("1"));
    EXPECT_TRUE(PreferCpuCull(256, CpuTerrainLimit(false), false));
    EXPECT_FALSE(PreferCpuCull(257, CpuTerrainLimit(false), false));
    EXPECT_TRUE(PreferCpuCull(384, CpuTerrainLimit(true), false));
    EXPECT_FALSE(PreferCpuCull(385, CpuTerrainLimit(true), false));
    EXPECT_FALSE(PreferCpuCull(0, CpuTerrainLimit(true), true));
    EXPECT_TRUE(PreferCpuCull(512, kCpuEntityDraws, false));
    EXPECT_FALSE(PreferCpuCull(513, kCpuEntityDraws, false));
}

TEST(CullWorkPolicy, SphereTestIsConservative) {
    float planes[6][4] = {{1, 0, 0, 1},  {-1, 0, 0, 1}, {0, 1, 0, 1},
                          {0, -1, 0, 1}, {0, 0, 1, 1},  {0, 0, -1, 1}};
    float sphere[4] = {2, 0, 0, 1};
    EXPECT_FALSE(SphereOutside(planes, sphere));
    sphere[0] = 2.001f;
    EXPECT_TRUE(SphereOutside(planes, sphere));
    sphere[3] = -1;
    EXPECT_FALSE(SphereOutside(planes, sphere));
    sphere[3] = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(SphereOutside(planes, sphere));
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
        EXPECT_TRUE(!outside || shaderOutside);
        rejected += outside;
    }
    EXPECT_GT(rejected, 100000);
}

TEST(CullWorkPolicy, BoundsMeasurementWindowForLimitedDevices) {
    EXPECT_FALSE(CompareEntityCull(0, 0, true));
    EXPECT_FALSE(CompareEntityCull(31, 512, false));
    EXPECT_TRUE(CompareEntityCull(256, 512, true));
    EXPECT_TRUE(CompareEntityCull(1024, 512, true));
    EXPECT_FALSE(CompareEntityCull(1025, 512, true));
    EXPECT_TRUE(CompareEntityCull(1025, 512, false));
    EXPECT_FALSE(CompareEntityCull(2049, 512, false));
}
