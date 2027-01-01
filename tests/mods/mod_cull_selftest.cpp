#include "client/features/mods/CullLists.hpp"
#include "client/features/mods/CullSight.hpp"
#include "client/features/worldview/ActorSight.hpp"
#include "client/systems/gfx/Frustum.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>
#include <limits>
#include <random>

namespace {
    using namespace perlin::mods::cull;
    using namespace std::chrono_literals;

    // A wall at z = 5, one block thick, with holes.
    struct Wall {
        std::vector<glm::ivec2> holes;
        bool operator()(int x, int y, int z) const {
            return z == 5 && std::ranges::find(holes, glm::ivec2(x, y)) == holes.end();
        }
    };

    TEST(CullSight, WallHidesOnlyWhatIsBehindIt) {
        Wall wall;
        Sight sight(glm::dvec3(0.5, 1.6, 0.5), wall);
        EXPECT_FALSE(sight.Visible({{0, 0, 8}, {1, 2, 9}}));
        EXPECT_FALSE(sight.Visible({{0, 0, 5.4}, {1, 2, 6.4}})) << "stands half in the wall";
        EXPECT_TRUE(sight.Visible({{0, 0, 3}, {1, 2, 4}}));
        EXPECT_TRUE(sight.Visible({{0, 0, 4.9}, {1, 2, 6}})) << "looks out of the wall";
        EXPECT_TRUE(sight.Visible({{0, 0, 5}, {1, 1, 6}})) << "the front of an opaque block is seen";
        EXPECT_TRUE(sight.Visible({{0, 1, 0}, {1, 2, 1}})) << "around the eye";
        EXPECT_TRUE(sight.Visible({{0, 0, -9}, {1, 2, -8}})) << "nothing stands behind the eye";
    }

    TEST(ActorSight, HidesLateAndShowsAtOnce) {
        perlin::worldview::ActorSight<Wall> sight;
        const glm::dvec3 eye(0.5, 1.6, 0.5), size(0.8, 1.9, 0.8);
        const glm::dvec3 front(0, 0, 3), back(0, 0, 8);
        const auto hidden = [&](double now, const glm::dvec3& at, uint64_t id = 8) {
            sight.Begin(eye, now);
            return sight.Hidden(id, at, at + size);
        };
        EXPECT_FALSE(sight.Hidden(8, back, back + size)) << "nobody is hidden before the first frame";
        EXPECT_TRUE(hidden(1.0, back));
        EXPECT_FALSE(hidden(1.0, front, 9)) << "each has its own answer";
        EXPECT_FALSE(hidden(1.005, front)) << "steps out of cover";
        EXPECT_FALSE(hidden(1.05, back)) << "and may go on for a moment behind it";
        EXPECT_TRUE(hidden(1.2, back));
        sight.blocks.holes.push_back({0, 1});
        EXPECT_FALSE(hidden(1.205, back)) << "somebody opened the wall";
        EXPECT_FALSE(hidden(0.5, back)) << "a clock that starts again asks again";
        sight.Clear();
        EXPECT_FALSE(sight.Hidden(8, back, back + size));
    }

    TEST(CullSight, FindsAHoleOfOneBlockAnywhere) {
        const glm::dvec3 eye(0.5, 1.6, 0.5);
        for (int x = -6; x <= 6; ++x)
            for (int y = -5; y <= 8; ++y) {
                Wall wall{{{x, y}}};
                Sight sight(eye, wall);
                // Where the line through the middle of the hole ends behind the wall.
                const glm::dvec3 way = glm::dvec3(x + 0.5, y + 0.5, 5.5) - eye;
                const glm::dvec3 at = eye + way * 1.9;
                const Box mob{at - glm::dvec3(0.4, 0.9, 0.4), at + glm::dvec3(0.4, 0.9, 0.4)};
                // Steeper lines than these cannot pass a hole that is one block deep.
                const bool through = std::abs(x) <= 4 && y >= -3 && y <= 6;
                EXPECT_EQ(sight.Visible(mob), through) << x << " " << y;
                const Box section{at - glm::dvec3(8), at + glm::dvec3(8, 8, 8) + glm::dvec3(0, 0, 30)};
                EXPECT_TRUE(sight.Visible(section)) << x << " " << y;
            }
    }

    // Every hidden answer is checked against many random lines through the same blocks.
    TEST(CullSight, HiddenBoxesHaveNoClearLine) {
        std::mt19937 random(7);
        const auto real = [&](double lo, double hi) {
            return std::uniform_real_distribution<double>(lo, hi)(random);
        };
        size_t hidden = 0, wrong = 0, lines = 0;
        for (int world = 0; world < 40; ++world) {
            std::vector<uint8_t> cells(32 * 32 * 32);
            for (auto& cell : cells)
                cell = real(0, 1) < 0.25;
            const auto opaque = [&](int x, int y, int z) {
                return x >= 0 && y >= 0 && z >= 0 && x < 32 && y < 32 && z < 32 &&
                       cells[static_cast<size_t>(x + 32 * (y + 32 * z))];
            };
            cells[16 + 32 * (16 + 32 * 16)] = 0;
            const glm::dvec3 eye(16.5, 16.5, 16.5);
            Sight sight(eye, opaque);
            for (int i = 0; i < 60; ++i) {
                const glm::dvec3 lo(real(0, 30), real(0, 30), real(0, 30));
                const Box box{lo, lo + glm::dvec3(real(.3, 1.2), real(.3, 2), real(.3, 1.2))};
                if (sight.Visible(box))
                    continue;
                ++hidden;
                for (int line = 0; line < 40; ++line) {
                    const glm::dvec3 to =
                        glm::mix(box.lo, box.hi, glm::dvec3(real(0, 1), real(0, 1), real(0, 1)));
                    // Small steps, unrelated to the walk under test.
                    bool clear = true;
                    for (int s = 0; s <= 2000 && clear; ++s) {
                        const glm::ivec3 at(glm::floor(glm::mix(eye, to, s / 2000.0)));
                        clear = !opaque(at.x, at.y, at.z);
                    }
                    ++lines;
                    wrong += clear;
                }
            }
        }
        EXPECT_GT(hidden, 200u);
        EXPECT_LT(static_cast<double>(wrong), static_cast<double>(lines) * 0.002)
            << "only slits far narrower than half a block may be missed";
    }

    TEST(CullSight, EyeInsideABlockSeesAll) {
        const auto all = [](int, int, int) {
            return true;
        };
        Sight sight(glm::dvec3(0.5), all);
        EXPECT_TRUE(sight.Visible({{20, 0, 20}, {21, 1, 21}}));
    }

    TEST(CullView, PlanesMatchTheFrustumOfTheRenderer) {
        const glm::dvec3 eye(1000.5, 70.25, -2000.75);
        const glm::mat4 projection = glm::perspective(glm::radians(70.f), 16.f / 9.f, 0.05f, 500.f);
        const glm::mat4 look =
            glm::lookAt(glm::vec3(eye), glm::vec3(eye) + glm::vec3(1, -0.2f, 0.3f), {0, 1, 0});
        const auto frustum = perlin::Frustum::FromViewProjection(projection * look);
        View view;
        view.eye = eye;
        view.SetPlanes(frustum.planes);
        std::mt19937 random(3);
        std::uniform_real_distribution<float> spread(-150, 150);
        int inside = 0;
        for (int i = 0; i < 4000; ++i) {
            const glm::vec3 lo = glm::vec3(eye) + glm::vec3(spread(random), spread(random), spread(random));
            const glm::vec3 hi = lo + glm::vec3(1, 2, 1);
            const bool expected = frustum.Visible(lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
            inside += expected;
            EXPECT_EQ(view.Touches({lo, hi}), expected);
        }
        EXPECT_GT(inside, 100);
        EXPECT_TRUE(view.Touches({eye - 1.0, eye + 1.0}));
    }

    TEST(CullBox, RefusesWhatIsNoBox) {
        const double nan = std::numeric_limits<double>::quiet_NaN(),
                     inf = std::numeric_limits<double>::infinity();
        EXPECT_TRUE((Box{{0, 0, 0}, {0, 1, 1}}.Valid()));
        EXPECT_FALSE((Box{{nan, 0, 0}, {1, 1, 1}}.Valid()));
        EXPECT_FALSE((Box{{0, 0, 0}, {1, inf, 1}}.Valid()));
        EXPECT_FALSE((Box{{2, 0, 0}, {1, 1, 1}}.Valid()));
        EXPECT_DOUBLE_EQ((Box{{0, 0, 0}, {1, 1, 1}}.Distance({4, 1, 0.5})), 3.0);
    }

    TEST(CullLists, PluginsAddUpAndEnd) {
        const TimePoint now{};
        Leases<ActorList> lists;
        lists.Set("a", {{1, 2}, true}, now + 5s);
        lists.Set("b", {{2, 3}, false}, TimePoint::max());
        auto merged = MergeActors(lists);
        EXPECT_EQ(merged.size(), 3u);
        EXPECT_TRUE(merged.at(1));
        EXPECT_FALSE(merged.at(2)) << "one plugin wants the tag gone";
        lists.Set("a", {{4}, true}, now + 5s);
        EXPECT_FALSE(MergeActors(lists).contains(1)) << "a new list replaces the old one";
        EXPECT_FALSE(lists.Expire(now + 4s));
        EXPECT_TRUE(lists.Expire(now + 5s));
        EXPECT_FALSE(lists.Expire(now + 1h)) << "no lease, no end";
        EXPECT_TRUE(lists.Drop("b"));
        EXPECT_TRUE(lists.Empty());
    }
}
