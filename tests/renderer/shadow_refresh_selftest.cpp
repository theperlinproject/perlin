#include "client/systems/renderer/gpu/passes/ShadowMath.hpp"

#include <gtest/gtest.h>

using namespace perlin::gpu::shadow;

TEST(ShadowRefresh, ChangedBlocksDoNotWaitForAFade) {
    EXPECT_EQ(NextRefresh({.viewChanged = true, .blocksChanged = true, .fading = true, .sinceBlocks = 10}),
              Refresh::Replace);
    EXPECT_EQ(NextRefresh({.blocksChanged = true, .sinceBlocks = 10}), Refresh::Replace);
}

TEST(ShadowRefresh, LoadingChunksAreTakenTogether) {
    EXPECT_EQ(NextRefresh({.viewChanged = true, .blocksChanged = true, .sinceBlocks = 0.1}), Refresh::None);
    EXPECT_EQ(NextRefresh({.blocksChanged = true, .building = true, .sinceBlocks = 10}), Refresh::None);
}

TEST(ShadowRefresh, TheSunFadesFromOneMapToTheNext) {
    EXPECT_EQ(NextRefresh({.viewChanged = true}), Refresh::Blend);
    EXPECT_EQ(NextRefresh({.periodic = true}), Refresh::Blend);
    EXPECT_EQ(NextRefresh({.viewChanged = true, .fading = true}), Refresh::None);
    EXPECT_EQ(NextRefresh({}), Refresh::None);
}
