#include "client/systems/renderer/BetaSky.hpp"
#include "client/systems/gfx/Lightmap.hpp"
#include <gtest/gtest.h>

TEST(BetaLighting, DayCycleAndLightmap) {
    using namespace perlin;
    const auto noon = BetaSky::Sample(6000, 0, 0);
    const auto night = BetaSky::Sample(18000, 0, 0);
    const auto storm = BetaSky::Sample(6000, 1, 1);
    ASSERT_TRUE(noon.skylight == 1 && noon.stars == 0);
    ASSERT_TRUE(night.skylight == 0 && night.stars == 0.5f);
    ASSERT_TRUE(storm.skylight == 0.47265625f);
    ASSERT_TRUE(night.angle == BetaSky::Sample(-6000, 0, 0).angle);
    Environment env;
    noon.Apply(env, 0, 0, 0);
    ASSERT_TRUE(env.skyColor.r == 128.0f / 255.0f && env.skyColor.b == 1);
    ASSERT_TRUE(BetaSky::Color(1).r < BetaSky::Color(0).r);
    // Quantized angle, daylight, stars and four sunrise channels, checked
    // against the supplied Beta client for a complete 24,000-tick day.
    uint32_t hash = 1;
    for (int tick = 0; tick < 24000; ++tick) {
        const auto sky = BetaSky::Sample(tick, 0, 0);
        sky.Apply(env, 0, 0, 0);
        const auto tint = env.sunriseColor;
        for (float sample : {sky.angle, sky.daylight, sky.stars, tint.r, tint.g, tint.b, tint.a})
            hash = hash * 31 + uint32_t(std::floor(sample * 255.0f + 0.5f));
    }
    ASSERT_TRUE(hash == 147405662);
    night.Apply(env, 0, 0, 0);
    ASSERT_TRUE(env.skyColor == glm::vec3(0));
    ASSERT_TRUE(env.cloudHeight == 108 && env.moonPhase == 0 && env.sunriseColor.w == 0);
    uint8_t map[kLightmapBytes];
    const auto at = [&](int sky, int block) {
        return map[(sky * 16 + block) * 4];
    };
    for (float level : {noon.skylight, night.skylight, storm.skylight}) {
        BuildBetaLightmap(level, false, 0, map);
        for (int s = 0; s < 16; ++s)
            for (int b = 0; b < 16; ++b) {
                const int i = (s * 16 + b) * 4;
                ASSERT_TRUE(map[i] == map[i + 1] && map[i] == map[i + 2] && map[i + 3] == 255);
                ASSERT_TRUE(!b || at(s, b) >= at(s, b - 1));
                ASSERT_TRUE(!s || at(s, b) >= at(s - 1, b));
            }
        ASSERT_TRUE(at(0, 0) == 13 && at(0, 15) == 255);
        ASSERT_TRUE(at(15, 0) == at(0, level == 1 ? 15 : level == 0 ? 4 : 10));
    }
    BuildBetaLightmap(1, true, 0, map);
    ASSERT_TRUE(at(15, 0) == at(0, 0) && at(0, 0) == 26);
}
