#include "client/systems/renderer/chunk/MeshJobLease.hpp"
#include <gtest/gtest.h>
#include <functional>
#include <utility>

TEST(MeshJobLease, LivesAsLongAsItsJob) {
    auto count = std::make_shared<std::atomic<int>>(0);
    std::function<void()> queued = [lease = perlin::MeshJobLease(count)] {};
    EXPECT_EQ(*count, 1);
    {
        auto copy = queued;
        // A moved-from std::function may still own a copy of its closure.
        auto worker = std::exchange(queued, nullptr);
        EXPECT_EQ(*count, 2);
        copy = {};
        worker();
        EXPECT_EQ(*count, 1);
    }
    EXPECT_EQ(*count, 0);
}
