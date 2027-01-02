#include "render/UiPrimitives.hpp"
#include <gtest/gtest.h>
#include <cmath>

TEST(ParticleBillboard, FacesTheCameraWithoutChangingSize) {
    for (float z : {-3.0f, 3.0f}) {
        perlin::ParticleInstance instance{{{2, 4, 6}, {2, 7, z}, {}, {0, 1, .125f}}, 0, {}};
        float corners[4][3];
        instance.ExpandCorners(corners, true);
        for (const auto& corner : corners) {
            const float x = corner[0] - 2, y = corner[1] - 4, dz = corner[2] - 6;
            EXPECT_NEAR(x * 2 + y * 7 + dz * z, 0, 0.00001f);
            EXPECT_NEAR(x * x + y * y + dz * dz, .03125f, .000001f);
        }
    }
}

TEST(ParticleBillboard, OtherBatchesRetainTheirSizeExpression) {
    perlin::ParticleInstance instance{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {2, 1, .25f}}, 0, {}};
    float corners[4][3];
    instance.ExpandCorners(corners);
    EXPECT_FLOAT_EQ(corners[0][0], -2.25f);
    EXPECT_FLOAT_EQ(corners[2][1], 2.25f);
}
