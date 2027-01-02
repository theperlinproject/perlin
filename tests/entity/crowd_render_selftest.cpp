#include "client/systems/entity/ActorJobs.hpp"
#include "client/systems/entity/CrowdPose.hpp"
#include "client/systems/entity/NametagLayout.hpp"

#include <gtest/gtest.h>
#include <atomic>
#include <thread>

using namespace perlin::entity;

TEST(CrowdRender, AdvancesEveryIndependentViewAndBuildsOnlyRequestedPoses) {
    perlin::ThreadPool workers(3);
    for (size_t count : {0u, 1u, 4u, 12u, 31u, 32u, 33u, 128u}) {
        SCOPED_TRACE(count);
        std::vector<size_t> jobs;
        std::vector<std::atomic<unsigned>> advances(2 * count), builds(2 * count);
        for (size_t i = 0; i < count; ++i)
            jobs.push_back(2 * i + 1);
        RunActorJobs(
            workers, jobs,
            [&](size_t i) {
                ++advances[i];
                return i % 3 == 0;
            },
            [&](size_t i) {
                EXPECT_EQ(advances[i].load(), 1u);
                ++builds[i];
            });
        for (size_t i = 0; i < advances.size(); ++i) {
            EXPECT_EQ(advances[i].load(), i % 2);
            EXPECT_EQ(builds[i].load(), (i % 2 && i % 3 == 0) ? 1u : 0u);
        }
    }
}

TEST(CrowdRender, SparseSmallScenesKeepTrackingAndPosesOnTheCaller) {
    perlin::ThreadPool workers(2);
    const auto caller = std::this_thread::get_id();
    std::vector<size_t> jobs{1, 2, 4, 5, 6, 8, 9, 10, 11, 12, 14, 16};
    std::vector<size_t> advanced, built;
    const auto original = jobs;
    RunActorJobs(
        workers, jobs,
        [&](size_t i) {
            EXPECT_EQ(std::this_thread::get_id(), caller);
            advanced.push_back(i);
            return i == 2 || i == 9;
        },
        [&](size_t i) {
            EXPECT_EQ(std::this_thread::get_id(), caller);
            built.push_back(i);
        });
    EXPECT_EQ(advanced, original);
    EXPECT_EQ(built, (std::vector<size_t>{2, 9}));
}

// A few mobs of a server pack take as long as a crowd of players.
TEST(CrowdRender, ExpensivePosesAreSharedInSmallGroups) {
    EXPECT_EQ(PoseHelpers(0, 500), 0u);
    EXPECT_EQ(PoseHelpers(1, 500), 0u) << "the caller does one itself";
    EXPECT_EQ(PoseHelpers(3, 30), 0u);
    EXPECT_EQ(PoseHelpers(3, 200), 2u);
    EXPECT_EQ(PoseHelpers(5, 90), 2u);
    EXPECT_EQ(PoseHelpers(12, 0), 3u) << "as without a measurement";
    EXPECT_EQ(PoseHelpers(60, 90), 2u) << "many cheap poses wake no crowd of threads";
    perlin::ThreadPool workers(3);
    std::vector<size_t> jobs{0, 1, 2, 3};
    std::vector<std::atomic<unsigned>> builds(4);
    RunActorJobs(
        workers, jobs,
        [](size_t i) {
            return i != 2;
        },
        [&](size_t i) {
            ++builds[i];
        },
        [](size_t i) {
            EXPECT_NE(i, 2u) << "only the poses that are built count";
            return 70.0f;
        });
    for (size_t i = 0; i < 4; ++i)
        EXPECT_EQ(builds[i].load(), i == 2 ? 0u : 1u);
}

TEST(CrowdRender, PoseSampleRate) {
    EXPECT_FALSE(SamePoseSample(1, 36, 0, 0.001));
    EXPECT_FALSE(SamePoseSample(1, 400, 1, 0));
    int builds = 0;
    for (int frame = 1; frame <= 600; ++frame) {
        int refresh = 0;
        for (int id = 1; id <= 100; ++id)
            refresh += !SamePoseSample(id, 400, (frame - 1) / 600.0, frame / 600.0);
        EXPECT_GE(refresh, 12);
        EXPECT_LE(refresh, 18);
        builds += refresh;
    }
    EXPECT_EQ(builds, 9000);
}

TEST(CrowdRender, PosesAreReusedUntilTheActorChanges) {
    struct Actor {
        uint64_t spawnSerial = 1, flags = 0, flagsExtended = 0;
        uint32_t swingSerial = 0, hurtSerial = 0;
        float scale = 1;
        std::string mainHand, offHand, armor[4];
    } actor;
    CrowdPose pose;
    EXPECT_FALSE(pose.Matches(actor, 0));
    EXPECT_FALSE(pose.CanCacheBody(actor));
    pose.Capture(actor, 0);
    EXPECT_TRUE(pose.CanCacheBody(actor));
    for (auto& item : actor.armor) {
        item = "minecraft:diamond_chestplate";
        EXPECT_FALSE(pose.CanCacheBody(actor));
        item = "minecraft:air";
        EXPECT_TRUE(pose.CanCacheBody(actor));
    }
    EXPECT_TRUE(pose.Matches(actor, 0));
    EXPECT_FALSE(pose.Matches(actor, 1));
    actor.mainHand = "minecraft:bow";
    EXPECT_FALSE(pose.Matches(actor, 0));
    pose.Capture(actor, 0);
    ++actor.swingSerial;
    EXPECT_FALSE(pose.Matches(actor, 0));
    pose.Capture(actor, 0);
    ++actor.spawnSerial;
    EXPECT_FALSE(pose.Matches(actor, 0));
}

TEST(CrowdRender, NametagLayout) {
    NametagLayout label;
    label.text = "Player";
    label.key = {1, 2, false, true, false};
    EXPECT_TRUE(label.Matches(label.key, "Player", ""));
    EXPECT_FALSE(label.Matches(label.key, "Player", "badge"));
    EXPECT_FALSE(label.Matches(label.key, "Updated", ""));
    EXPECT_FALSE(label.Matches({1, 3, false, true, false}, "Player", ""));
    EXPECT_FALSE(label.Matches({1, 2, false, true, true}, "Player", ""));
    EXPECT_EQ(NametagLayout::TextOpacity(false, false, false), 1.0f);
    EXPECT_EQ(NametagLayout::TextOpacity(false, false, true), 1.0f);
    EXPECT_EQ(NametagLayout::TextOpacity(true, false, false), 32.0f / 255.0f);
    EXPECT_EQ(NametagLayout::TextOpacity(false, true, false), 1.0f);
    EXPECT_EQ(NametagLayout::TextOpacity(false, true, true), 32.0f / 255.0f);
    EXPECT_EQ(NametagLayout::TextOpacity(true, true, false), 32.0f / 255.0f);
}

TEST(CrowdRender, SameFrameTagReuseRequiresExactLayout) {
    NametagLayout scratch;
    std::vector<NametagLayout> cache;
    NametagLayout::Key key{1, 2, false, true, true};
    auto& first = SelectNametagLayout(cache, scratch, key, "label", "", 1);
    first.text = "label";
    first.key = key;
    EXPECT_EQ(&first, &SelectNametagLayout(cache, scratch, key, "label", "", 1));
    EXPECT_NE(&first, &SelectNametagLayout(cache, scratch, key, "label", "badge", 1));
    ++key.revision;
    EXPECT_NE(&first, &SelectNametagLayout(cache, scratch, key, "label", "", 1));
    EXPECT_EQ(&scratch, &SelectNametagLayout(cache, scratch, key, std::string(257, 'x'), "", 1));
}
