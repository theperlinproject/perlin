#include "client/systems/actor/EntityVisibility.hpp"
#include "client/systems/renderer/gpu/passes/SpectatorVisibility.hpp"
#include <gtest/gtest.h>
#include <limits>

TEST(SpectatorVisibility, EquipmentAndGracePeriod) {
    using namespace perlin::entity;
    constexpr uint64_t invisible = 1ull << 5;
    ASSERT_TRUE(PlayerModelHidden(invisible, 1, true, false));
    ASSERT_TRUE(!PlayerModelHidden(invisible, 1, true, true));
    ASSERT_TRUE(PlayerModelHidden(invisible, 1, false, true));
    ASSERT_TRUE(PlayerModelHidden(invisible, 0, true, true));
    ASSERT_TRUE(PlayerModelHidden(invisible, std::numeric_limits<float>::quiet_NaN(), true, true));
    ASSERT_TRUE(!RenderHiddenEquipment(invisible, 1, true, true));
    ASSERT_TRUE(RenderHiddenEquipment(invisible, 1, true, false));
    unsigned grace = perlin::NextCullGrace(0, true, true);
    ASSERT_TRUE(grace == 3);
    for (unsigned i = 0; i < 3; ++i) {
        grace = perlin::NextCullGrace(grace, true, false);
        ASSERT_TRUE(grace == 2 - i);
    }
    ASSERT_TRUE(perlin::NextCullGrace(1, true, true) == 3);
    ASSERT_TRUE(perlin::NextCullGrace(3, false, true) == 0);
}
