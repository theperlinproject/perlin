#include "client/systems/renderer/CustomSky.hpp"
#include "client/systems/gfx/SkyGeometry.hpp"
#include "client/systems/gfx/Frustum.hpp"

#include <gtest/gtest.h>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

using namespace perlin;

namespace {}

TEST(CustomSky, ParsesLayers) {
    sky::Layer l;
    std::string error;
    EXPECT_TRUE(
        sky::ParseLayer("startFadeIn=18:00\nendFadeIn=19:00\nendFadeOut=6:00\nblend=add\nrotate=true\n"
                        "speed=0.5\naxis=1 0 0\n",
                        "optifine/sky/world0", 1, l, error));
    EXPECT_EQ(l.source, "optifine/sky/world0/sky1.png");
    EXPECT_EQ(l.startFadeIn, 12000);
    EXPECT_EQ(l.endFadeIn, 13000);
    EXPECT_EQ(l.endFadeOut, 0);
    EXPECT_EQ(l.startFadeOut, 23000);
    EXPECT_NEAR(sky::FadeBrightness(l, 12500), 0.5f, 1e-3f);
    EXPECT_NEAR(sky::FadeBrightness(l, 18000), 1.0f, 1e-3f);
    EXPECT_NEAR(sky::FadeBrightness(l, 23500), 0.5f, 1e-3f);
    EXPECT_NEAR(sky::FadeBrightness(l, 6000), 0.0f, 1e-3f);
    EXPECT_EQ(l.axis, glm::vec3(0.0f, 0.0f, -1.0f));
    EXPECT_EQ(l.blend, sky::Blend::Add);
    EXPECT_NEAR(l.speed, 0.5f, 1e-3f);

    sky::Layer always;
    EXPECT_TRUE(sky::ParseLayer("source=./clouds.png\nblend=alpha\nrotate=false\nweather=clear rain\n",
                                "mcpatcher/sky/world0", 2, always, error));
    EXPECT_EQ(always.source, "mcpatcher/sky/world0/clouds.png");
    EXPECT_FALSE(always.timed);
    EXPECT_NEAR(sky::FadeBrightness(always, 777), 1.0f, 1e-3f);
    EXPECT_TRUE(always.clear);
    EXPECT_TRUE(always.rain);
    EXPECT_FALSE(always.thunder);

    sky::Layer bad;
    EXPECT_FALSE(sky::ParseLayer("startFadeIn=18:00\n", "optifine/sky/world0", 3, bad, error));
}

TEST(CustomSky, HeightAndDayRanges) {
    std::string error;

    sky::Layer ranges;
    EXPECT_TRUE(sky::ParseLayer("heights=(-64)-0 100-120\ndays=0 2-3\ndaysLoop=4\nsource=~/sky/x.png\n",
                                "optifine/sky/world0", 4, ranges, error));
    ASSERT_EQ(ranges.heights.size(), 2);
    EXPECT_EQ(ranges.heights[0], std::make_pair(-64, 0));
    EXPECT_EQ(ranges.days.size(), 2);
    EXPECT_EQ(ranges.daysLoop, 4);
    EXPECT_EQ(ranges.source, "optifine/sky/x.png");
}

TEST(CustomSky, CloudVisibility) {
    const glm::mat4 cloudProjection = glm::perspectiveRH_ZO(glm::radians(70.0f), 1.0f, 0.05f, 512.0f);
    const auto cloudFrustum = [&](float up) {
        return Frustum::FromViewProjection(
            cloudProjection * glm::lookAtRH(glm::vec3(0), glm::vec3(0, up, 0), glm::vec3(0, 0, 1)));
    };
    EXPECT_FALSE(CloudMeshVisible(cloudFrustum(1.0f), 0.0f, -12.0f, 0.0f, 8));
    EXPECT_TRUE(CloudMeshVisible(cloudFrustum(-1.0f), 0.0f, -12.0f, 0.0f, 8));
    EXPECT_FALSE(CloudMeshVisible(cloudFrustum(-1.0f), 0.0f, 12.0f, 0.0f, 8));
    EXPECT_TRUE(CloudMeshVisible(cloudFrustum(1.0f), 0.0f, 12.0f, 0.0f, 8));
    EXPECT_TRUE(CloudMeshVisible(cloudFrustum(1.0f), 0.0f, -2.0f, 0.0f, 8));
    EXPECT_FALSE(CloudMeshVisible(cloudFrustum(1.0f), 145.0f, 10.0f, 0.0f, 8));
    EXPECT_TRUE(CloudMeshVisible(cloudFrustum(1.0f), 145.0f, 10.0f, 0.0f, 10));
}

TEST(CustomSky, UnrestrictedSkySurvivesRainAndThunder) {
    std::string error;
    std::vector<sky::Layer> layers(2);
    ASSERT_TRUE(sky::ParseLayer("blend=alpha", "optifine/sky/world0", 1, layers[0], error));
    ASSERT_TRUE(sky::ParseLayer("weather=clear", "optifine/sky/world0", 2, layers[1], error));
    layers[1].texture = 1;
    sky::Inputs in;
    EXPECT_EQ(sky::Evaluate(layers, in).size(), 2u);
    in.rain = 1.0f;
    for (float thunder : {0.0f, 0.5f, 1.0f}) {
        in.thunder = thunder;
        const auto draws = sky::Evaluate(layers, in);
        ASSERT_EQ(draws.size(), 1u);
        EXPECT_EQ(draws.front().texture, 0);
        EXPECT_FLOAT_EQ(draws.front().brightness, 1.0f);
    }
}

TEST(CustomSky, WeatherHidesLayers) {
    std::string error;

    sky::Layer always;
    EXPECT_TRUE(sky::ParseLayer("source=./clouds.png\nblend=alpha\nrotate=false\nweather=clear rain\n",
                                "mcpatcher/sky/world0", 2, always, error));

    sky::Set set;
    set.layers.push_back(always);
    sky::Inputs in;
    in.rain = 1.0f;
    in.thunder = 0.0f;
    auto draws = sky::Evaluate(set.layers, in);
    ASSERT_EQ(draws.size(), 1);
    EXPECT_NEAR(draws[0].brightness, 1.0f, 1e-3f);
    set.layers[0].rain = false;
    draws = sky::Evaluate(set.layers, in);
    EXPECT_TRUE(draws.empty());
}

TEST(CustomSky, BoxFaces) {
    const auto box = BuildCustomSkyBox();
    const glm::mat4 turn = glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), glm::vec3(0, 1, 0));
    const glm::vec3 expected[6] = {{0, -1, 0}, {0, 1, 0}, {0, 0, 1}, {-1, 0, 0}, {0, 0, -1}, {1, 0, 0}};
    for (int side = 0; side < 6; side++) {
        glm::vec3 centre(0.0f);
        for (int i = 0; i < 4; i++) {
            const TextureVertex& v = box[static_cast<size_t>(side) * 4 + i];
            centre += glm::vec3(turn * glm::vec4(v.x, v.y, v.z, 1.0f)) / 4.0f;
        }
        EXPECT_LT(glm::length(centre / 100.0f - expected[side]), 1e-3f);
    }
}

TEST(CustomSky, EndBox) {
    const auto end = BuildEndSkyBox();
    ASSERT_EQ(end.size(), 24);
    glm::vec3 sum(0.0f);
    for (int face = 0; face < 6; face++) {
        glm::vec3 centre(0.0f);
        for (int i = 0; i < 4; i++) {
            const TextureVertex& v = end[static_cast<size_t>(face) * 4 + i];
            centre += glm::vec3(v.x, v.y, v.z) / 4.0f;
            EXPECT_TRUE(v.u == 0.0f || v.u == 16.0f);
        }
        EXPECT_NEAR(glm::length(centre), 100.0f, 1e-3f);
        sum += centre;
    }
    EXPECT_LT(glm::length(sum), 1e-3f);
}

TEST(CustomSky, SunLayer) {
    std::string error;

    sky::Layer sun;
    EXPECT_TRUE(sky::ParseLayer("source=./sun.png\nblend=alpha\n", "optifine/sky/world0", 0, sun, error));
    EXPECT_EQ(sun.source, "optifine/sky/world0/sun.png");
    EXPECT_EQ(sun.blend, sky::Blend::Alpha);
}

TEST(CustomSky, LevelsKeepEveryFaceWhole) {
    Texture sheet;
    sheet.width = 48;
    sheet.height = 32;
    sheet.pixels.assign(48 * 32 * 4, 200);
    const auto levels = sky::WithSmallerLevels(sheet);
    // A face is 16 pixels wide, and the sheet has 3 by 2 of them.
    ASSERT_EQ(levels.size(), 5u);
    for (size_t i = 0; i < levels.size(); i++) {
        EXPECT_EQ(levels[i].width, 48 >> i);
        EXPECT_EQ(levels[i].height, 32 >> i);
        EXPECT_EQ(levels[i].pixels.size(), static_cast<size_t>(levels[i].width) * levels[i].height * 4);
        EXPECT_EQ(levels[i].pixels.front(), 200);
    }
}
