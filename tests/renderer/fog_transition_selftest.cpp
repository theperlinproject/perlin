#include "client/systems/renderer/FogTransition.hpp"
#include <gtest/gtest.h>

using namespace perlin;

TEST(FogTransition, NetherCrossingAndReversal) {
    FogTransition history;
    const auto sample = [&](float value, float dt) {
        FogState f;
        f.color = glm::vec4(value);
        f.environmentalEnd = f.renderDistanceEnd = f.cloudEnd = value;
        return history.Update(f, true, 7, Dimension::Nether, value ? "warped_forest" : "basalt_deltas", false,
                              dt);
    };
    EXPECT_FLOAT_EQ(sample(0, .1f).color.x, 0);
    EXPECT_FLOAT_EQ(sample(1, .25f).color.x, .25f);
    EXPECT_FLOAT_EQ(sample(1, .25f).environmentalEnd, .5f);
    EXPECT_FLOAT_EQ(sample(0, .5f).renderDistanceEnd, .25f);
    EXPECT_FLOAT_EQ(sample(0, .5f).cloudEnd, 0);
}

TEST(FogTransition, NewWorldAndMediumResetHistory) {
    FogTransition history;
    FogState dark, bright;
    bright.color = glm::vec4(1);
    history.Update(dark, true, 1, Dimension::Nether, "basalt", false, 0);
    EXPECT_EQ(history.Update(bright, true, 2, Dimension::Nether, "warped", false, 0).color.x, 1);
    EXPECT_FLOAT_EQ(history.Update(dark, true, 2, Dimension::Nether, "warped", true, .07f).color.x, .5f);
    EXPECT_EQ(history.Update(dark, true, 2, Dimension::Overworld, "plains", false, 0).color.x, 0);
}
