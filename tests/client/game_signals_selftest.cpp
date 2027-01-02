#include "client/platform/GameSignals.hpp"
#include <gtest/gtest.h>
using G = perlin::platform::GameSignals;
TEST(GameSignals, ClassifiesActivity) {
    G g;
    ASSERT_TRUE(!g.Battery());
    g.mode = 3;
    ASSERT_TRUE(g.Battery());
    g.mode = 2;
    ASSERT_TRUE(!g.Battery());
    ASSERT_TRUE(G::Classify(true, true, false, false) == G::Loading);
    ASSERT_TRUE(G::Classify(false, false, false, false) == G::Menu);
    ASSERT_TRUE(G::Classify(false, true, true, false) == G::Local);
    ASSERT_TRUE(G::Classify(false, true, false, false) == G::Online);
    ASSERT_TRUE(G::Classify(false, true, false, true) == G::Replay);
}
