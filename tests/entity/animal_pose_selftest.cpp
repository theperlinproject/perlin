#include "client/systems/actor/EntityTracker.hpp"
#include "client/systems/entity/AnimalVariables.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "world/movement/PlayerPhysics.hpp"

#include <cmath>
#include <functional>
#include <gtest/gtest.h>
#include <numbers>
#include <vector>

using namespace perlin;
using namespace perlin::entity;

namespace {
    constexpr uint64_t id = 7;
    constexpr double kPi = std::numbers::pi;

    class Animal {
    public:
        EntityTracker tracker;
        QueryContext context;

        explicit Animal(const std::string& type) {
            tracker.AddEntity(id, 9, "minecraft:" + type, {0.5, 64.0, 0.5}, 0, 0, 0, 0, 1, 0, 0, 0);
            context.e = &actor;
            tick();
        }
        void tick(int count = 1) {
            for (int i = 0; i < count; ++i)
                tracker.TickInterpolation();
            EXPECT_TRUE(tracker.Find(id, actor));
        }
        double query(const std::string& name, float partial = 1.0f) {
            context.partial = partial;
            molang::Value out;
            EXPECT_TRUE(EvalEntityQuery(context, name, {}, out)) << name;
            return out.n;
        }
        double script(const std::string& text, float partial = 1.0f) {
            context.partial = partial;
            SetAnimalVariables(context, scope.variables);
            return molang::Expr::Parse(text)->Number(scope);
        }
        // The largest step between two pictures at 240 per second, over a number of ticks.
        double largestStep(int ticks, const std::function<double(float)>& value,
                           const std::function<void(int)>& before = {}) {
            double last = value(1.0f), most = 0.0;
            for (int i = 0; i < ticks; ++i) {
                if (before)
                    before(i);
                tick();
                for (int step = 1; step <= 12; ++step) {
                    const double now = value(static_cast<float>(step) / 12.0f);
                    most = std::max(most, std::abs(now - last));
                    last = now;
                }
            }
            return most;
        }
        Entity actor;

    private:
        molang::Scope scope;
    };

    void settle(Animal& animal, bool ground) {
        animal.tracker.Move(id, {0.5, 64.0, 0.5}, 0, 0, 0, ground);
    }
}

TEST(AnimalPose, WingsBeatInTheAirAndRestOnTheGround) {
    for (const std::string type : {"chicken", "parrot"}) {
        SCOPED_TRACE(type);
        Animal bird(type);
        settle(bird, true);
        bird.tick(200);
        EXPECT_EQ(bird.query("wing_flap_speed"), 0.0);
        settle(bird, false);
        double position = bird.query("wing_flap_position"), push = 1.0;
        for (int i = 0; i < 40; ++i) {
            push = std::max(push, 1.0) * 0.9;
            position += push * 2.0;
            bird.tick();
            EXPECT_EQ(bird.query("wing_flap_speed"), 1.0) << i;
            EXPECT_NEAR(bird.query("wing_flap_position"), position, 0.001) << i;
        }
        settle(bird, true);
        for (const double speed : {0.7, 0.4, 0.1, 0.0}) {
            bird.tick();
            EXPECT_NEAR(bird.query("wing_flap_speed"), speed, 1e-5);
        }
    }
    Animal chicken("chicken");
    settle(chicken, false);
    chicken.tick(3);
    const double position = chicken.query("wing_flap_position"), speed = chicken.query("wing_flap_speed");
    EXPECT_NEAR(chicken.script("variable.wing_flap"), (std::sin(position) + 1.0) * speed * 180.0 / kPi, 0.01);
    const auto flap = [&](float partial) {
        return chicken.script("variable.wing_flap", partial);
    };
    // 1.8 radians a tick is the fastest beat.
    EXPECT_LT(chicken.largestStep(60, flap,
                                  [&](int i) {
                                      settle(chicken, i % 20 > 12);
                                  }),
              1.8 / 12 * 57.3 * 1.5);
}

TEST(AnimalPose, DragonsBeatSlowerWhenTheyFlyFast) {
    Animal dragon("ender_dragon");
    const auto beat = [&](glm::dvec3 step) {
        dragon.tracker.Move(id, dragon.actor.pos, 0, 0, 0, false);
        dragon.tick();
        const double before = dragon.query("wing_flap_position");
        dragon.tracker.Move(id, dragon.actor.pos + step, 0, 0, 0, false, EntityTracker::MoveKind::Lerp, 1);
        dragon.tick();
        const glm::dvec3 moved = dragon.actor.pos - dragon.actor.prevPos;
        EXPECT_NEAR(dragon.query("wing_flap_position") - before,
                    0.2 / (10.0 * std::hypot(moved.x, moved.z) + 1.0) * std::pow(2.0, -moved.y), 1e-4);
        return dragon.query("wing_flap_position") - before;
    };
    EXPECT_NEAR(beat({}), 0.2, 1e-4);
    EXPECT_LT(beat({3, 0, 0}), 0.05);
    EXPECT_GT(beat({0, -1.5, 0}), beat({0, 1.5, 0}));
    dragon.tracker.SetFlags(id, flag::Sitting);
    const double before = dragon.query("wing_flap_position");
    dragon.tick();
    EXPECT_NEAR(dragon.query("wing_flap_position") - before, 0.1, 1e-4);
}

TEST(AnimalPose, CatsLieDownAndGetUp) {
    Animal cat("cat");
    EXPECT_EQ(cat.script("variable.state"), 3) << "a cat that does nothing walks";
    cat.tracker.SetFlags(id, flag::Resting);
    double body = 0.0, tail = 0.0;
    for (int i = 0; i < 20; ++i) {
        cat.tick();
        body = std::min(body + 0.15, 1.0);
        tail = std::min(tail + 0.08, 1.0);
        EXPECT_NEAR(cat.script("variable.liedownamount"), body, 1e-5) << i;
        EXPECT_NEAR(cat.script("variable.liedownamounttail"), tail, 1e-5) << i;
        EXPECT_NEAR(cat.script("variable.liedownamount", 0.5f), (body + std::max(body - 0.15, 0.0)) / 2,
                    0.08);
    }
    EXPECT_EQ(cat.script("variable.state"), 4);
    cat.tracker.SetFlags(id, 0);
    for (int i = 0; i < 10; ++i) {
        cat.tick();
        body = std::max(body - 0.22, 0.0);
        tail = std::max(tail - 0.13, 0.0);
        EXPECT_NEAR(cat.script("variable.liedownamount"), body, 1e-5) << i;
        EXPECT_NEAR(cat.script("variable.liedownamounttail"), tail, 1e-5) << i;
    }
    for (const std::string type : {"cat", "ocelot"}) {
        Animal animal(type);
        const auto state = [&](uint64_t flags) {
            animal.tracker.SetFlags(id, flags);
            animal.tick();
            return animal.script("variable.state");
        };
        EXPECT_EQ(state(flag::Sneaking | flag::Sprinting | flag::Sitting), 0);
        EXPECT_EQ(state(flag::Sprinting | flag::Sitting), 1);
        EXPECT_EQ(state(flag::Sitting | flag::Resting), 2);
        EXPECT_EQ(state(flag::Resting), type == "cat" ? 4 : 3);
    }
}

TEST(AnimalPose, CatsLieBesideASleepingPlayer) {
    Animal cat("cat");
    cat.tracker.SetFlags(id, flag::Resting);
    cat.tracker.AddPlayer(8, 10, "uuid", "sleeper", {1.5, 64.0, 0.5}, 0, 0, 0, 0, "");
    cat.tick();
    EXPECT_EQ(cat.script("variable.lieonplayer"), 0);
    cat.tracker.SetSleeping(8, true);
    cat.tick();
    EXPECT_EQ(cat.script("variable.lieonplayer"), 1);
}

TEST(AnimalPose, FishSwimOneStepATickAndFasterWhenTheyMove) {
    for (const std::string type : {"cod", "salmon", "pufferfish", "tropicalfish"}) {
        Animal fish(type);
        const double start = fish.script("variable.animationamount");
        fish.tick(10);
        EXPECT_NEAR(fish.script("variable.animationamount"), start + 10.0, 1e-4) << type;
        EXPECT_NEAR(fish.script("variable.animationamountprev"), start + 9.0, 1e-4) << type;
    }
}

TEST(AnimalPose, TropicalFishTakeTheirModelAndPattern) {
    Animal fish("tropicalfish");
    fish.tracker.SetVariant(id, 0, 3, std::nullopt);
    fish.tick();
    EXPECT_EQ(fish.script("variable.tropicalfish.base * 100 + variable.tropicalfish.pattern"), 3);
    fish.tracker.SetVariant(id, 1, 5, std::nullopt);
    fish.tick();
    EXPECT_EQ(fish.script("variable.tropicalfish.base * 100 + variable.tropicalfish.pattern"), 111);
}

TEST(AnimalPose, WolvesShakeForTwoSeconds) {
    Animal wolf("wolf");
    EXPECT_EQ(wolf.query("is_shaking_wetness"), 0);
    wolf.tracker.ShakeWetness(id, true);
    for (int i = 0; i < 40; ++i) {
        wolf.tick();
        EXPECT_EQ(wolf.query("is_shaking_wetness"), 1) << i;
        EXPECT_NEAR(wolf.query("shake_angle"), i * 0.05, 1e-4) << i;
    }
    wolf.tick(2);
    EXPECT_EQ(wolf.query("is_shaking_wetness"), 0);
    EXPECT_EQ(wolf.query("shake_angle"), 0);
    wolf.tracker.ShakeWetness(id, true);
    wolf.tick(5);
    wolf.tracker.ShakeWetness(id, true);
    wolf.tick();
    EXPECT_NEAR(wolf.query("shake_angle"), 0.25, 1e-4) << "a second event does not start again";
    wolf.tracker.ShakeWetness(id, false);
    wolf.tick();
    EXPECT_EQ(wolf.query("is_shaking_wetness"), 0) << "the server stops it";
}

TEST(AnimalPose, WolvesTiltTheirHeadAndCarryTheirTail) {
    Animal wolf("wolf");
    wolf.tracker.SetFlags(id, flag::Interested);
    double roll = 0.0;
    for (int i = 0; i < 20; ++i) {
        wolf.tick();
        roll += (1.0 - roll) * 0.4;
        EXPECT_NEAR(wolf.query("head_roll_angle"), roll * 0.15 * kPi, 1e-5) << i;
    }
    EXPECT_NEAR(wolf.query("tail_angle"), 0.62831855, 1e-6);
    wolf.tracker.SetFlags(id, flag::Tamed);
    wolf.tracker.SetAttribute(id, "minecraft:health", 0, 10, 40);
    wolf.tick();
    EXPECT_NEAR(wolf.query("tail_angle"), (0.25 * 0.4 + 0.15) * kPi, 1e-5);
    wolf.tracker.SetFlags(id, flag::Tamed | flag::Angry);
    wolf.tick();
    EXPECT_NEAR(wolf.query("tail_angle"), 1.5393804, 1e-6);
}

TEST(AnimalPose, HorsesRearAndComeDown) {
    for (const std::string type : {"horse", "donkey", "mule", "skeleton_horse", "zombie_horse"}) {
        SCOPED_TRACE(type);
        Animal horse(type);
        horse.tracker.SetFlags(id, flag::Rearing);
        EXPECT_EQ((horse.tick(), horse.query("is_standing")), 1);
        double stand = 0.45;
        for (int i = 0; i < 20; ++i) {
            EXPECT_NEAR(horse.script("variable.stand_anim"), stand, 1e-4) << i;
            stand = std::min(stand + (1.0 - stand) * 0.4 + 0.05, 1.0);
            horse.tick();
        }
        horse.tracker.SetFlags(id, 0);
        stand = 1.0;
        for (int i = 0; i < 20; ++i) {
            horse.tick();
            stand = std::max(stand + (0.8 * stand * stand * stand - stand) * 0.6 - 0.05, 0.0);
            EXPECT_NEAR(horse.script("variable.stand_anim"), stand, 1e-4) << i;
        }
        int shakes = 0, longest = 0, run = 0;
        for (int i = 0; i < 20000; ++i) {
            horse.tick();
            const bool shaking = horse.script("variable.shake_tail") != 0;
            shakes += shaking && run == 0;
            run = shaking ? run + 1 : 0;
            longest = std::max(longest, run);
        }
        EXPECT_NEAR(shakes, 100, 45) << "once in 200 ticks";
        EXPECT_GE(longest, 7);
        EXPECT_LE(longest, 2 * 20) << "one shake can follow right after another";
    }
    Animal horse("horse");
    EXPECT_EQ(horse.query("is_grazing"), 0);
    horse.tracker.SetNumber(id, &Actor::horseFlags, 0x20);
    horse.tick();
    EXPECT_EQ(horse.query("is_grazing"), 1);
}

TEST(AnimalPose, PolarBearsStandUpInSixTicks) {
    Animal bear("polar_bear");
    EXPECT_EQ(bear.query("standing_scale"), 0);
    bear.tracker.SetFlags(id, flag::Rearing);
    for (int i = 1; i <= 8; ++i) {
        bear.tick();
        EXPECT_NEAR(bear.query("standing_scale"), std::pow(std::min(i, 6) / 6.0, 2), 1e-5) << i;
    }
    bear.tracker.SetFlags(id, 0);
    bear.tick();
    EXPECT_NEAR(bear.query("standing_scale", 0.5f), std::pow(5.5 / 6.0, 2), 1e-5);
}

TEST(AnimalPose, SheepGrazeForTwoSeconds) {
    Animal sheep("sheep");
    EXPECT_EQ(sheep.query("is_grazing"), 0);
    sheep.tracker.EatGrass(id);
    int ticks = 0;
    for (sheep.tick(); sheep.query("is_grazing") != 0; sheep.tick())
        ++ticks;
    EXPECT_EQ(ticks, 39);
}

TEST(AnimalPose, PandasSitLieRollAndSneeze) {
    Animal panda("panda");
    const auto expectCourse = [&](const char* query, double from, double step) {
        for (int i = 1; i <= 10; ++i) {
            panda.tick();
            EXPECT_NEAR(panda.query(query), std::clamp(from + i * step, 0.0, 1.0), 1e-5) << query << i;
        }
    };
    panda.tracker.SetFlags(id, flag::TransitionSitting);
    expectCourse("sit_amount", 0.0, 0.15);
    panda.tracker.SetFlags(id, flag::Sitting);
    expectCourse("sit_amount", 1.0, 0.0);
    panda.tracker.SetFlags(id, flag::Sitting | flag::TransitionSitting);
    expectCourse("sit_amount", 1.0, -0.19);
    panda.tracker.SetFlags(id, 0);
    panda.tracker.SetFlagsExtended(id, flag::LayingDown.bit);
    expectCourse("lie_amount", 0.0, 0.15);
    panda.tracker.SetFlagsExtended(id, 0);
    expectCourse("lie_amount", 1.0, -0.19);
    for (const auto& [query, moving] :
         {std::pair{"roll_counter", flag::Rolling}, {"sneeze_counter", flag::Sneezing}}) {
        EXPECT_EQ(panda.query(query), 0);
        panda.tracker.SetFlagsExtended(id, moving.bit);
        for (int i = 1; i <= 32; ++i) {
            panda.tick();
            EXPECT_EQ(panda.query(query), i) << query;
            EXPECT_EQ(panda.query(query, 0.25f), i - 0.75) << query;
        }
        panda.tracker.SetFlagsExtended(id, 0);
        panda.tick();
        EXPECT_EQ(panda.query(query), 0) << query;
    }
}

TEST(AnimalPose, SquidsPumpAndTurn) {
    for (const bool water : {true, false}) {
        SCOPED_TRACE(water);
        Animal squid("squid");
        motion::Terrain terrain;
        terrain.query = [water](int, int, int) {
            physics::BlockShape block;
            block.fluid = water ? 1 : 0;
            block.fluidDepth = 0;
            block.fluidLevel = 1.0f;
            return block;
        };
        squid.tracker.SetPredictionTerrain(std::move(terrain));
        squid.tracker.SetBoundingBox(id, 0.95f, 0.95f);
        double most = 0.0, least = 1000.0;
        const double start = squid.script("variable.squid.swim_rotation");
        const auto tentacles = [&](float partial) {
            const double angle = squid.script("variable.squid.tentacle_angle", partial);
            most = std::max(most, angle);
            least = std::min(least, angle);
            return angle;
        };
        EXPECT_LT(squid.largestStep(600, tentacles), 3.0);
        EXPECT_EQ(squid.query("is_in_water"), water);
        EXPECT_NEAR(most, 45.0, 1.0) << "open";
        EXPECT_NEAR(least, 0.0, 1.0) << "closed";
        const auto roll = [&](float partial) {
            return squid.script("variable.squid.swim_rotation", partial);
        };
        EXPECT_LE(squid.largestStep(200, roll), 1.5 * kPi / 12.0 + 0.001);
        EXPECT_EQ(squid.script("variable.squid.swim_rotation") > start, water);
    }
}

TEST(AnimalPose, VillagersCrossTheirArmsWhenTheyWantToTrade) {
    for (const std::string type : {"villager_v2", "wandering_trader"}) {
        Animal villager(type);
        const auto arms = [&](float partial) {
            return villager.script("variable.raise_arms", partial);
        };
        EXPECT_EQ(arms(1.0f), 0);
        villager.tracker.SetFlagsExtended(id, flag::TradeInterest.bit);
        EXPECT_LT(villager.largestStep(6, arms), 0.03);
        EXPECT_EQ(arms(1.0f), 1);
        villager.tracker.SetFlagsExtended(id, 0);
        EXPECT_LT(villager.largestStep(6, arms), 0.03);
        EXPECT_EQ(arms(1.0f), 0);
    }
}

TEST(AnimalPose, GoatsLowerTheirHeadAndLoseTheirHorns) {
    Animal goat("goat");
    EXPECT_EQ(goat.script("variable.should_bow_head"), 0);
    goat.tracker.SetFlagsExtended(id, flag::RamAttack.bit);
    goat.tracker.SetNumber(id, &Actor::hornCount, 1);
    goat.tick();
    EXPECT_EQ(goat.script("variable.should_bow_head"), 1);
    EXPECT_EQ(goat.script("variable.goat_has_left_horn"), 1);
    EXPECT_EQ(goat.script("variable.goat_has_right_horn"), 0);
    goat.tracker.SetNumber(id, &Actor::hornCount, 2);
    goat.tick();
    EXPECT_EQ(goat.script("variable.goat_has_right_horn"), 1);
}

TEST(AnimalPose, HitVehiclesCountDownWithoutGoingBack) {
    Animal cart("minecart");
    cart.tracker.SetVehicleHit(id, 10, -1, 30);
    cart.tick();
    const auto hurt = [&](float partial) {
        return cart.query("hurt_time", partial) - partial;
    };
    // The server sends the same count one tick late.
    EXPECT_LT(cart.largestStep(9, hurt,
                               [&](int i) {
                                   cart.tracker.SetVehicleHit(id, 10 - i, -1, 30 + i);
                               }),
              1.01);
    EXPECT_EQ(cart.query("hurt_direction"), -1);
    EXPECT_EQ(cart.query("structural_integrity"), 40);
    EXPECT_EQ(cart.query("hurt_time"), 0);
}

TEST(AnimalPose, MinecartsFollowTheRails) {
    // Flat to the east, then up, then flat again one block higher, then a curve to the south.
    Animal cart("minecart");
    motion::Terrain terrain;
    terrain.rail = [](int x, int y, int z) -> std::optional<int> {
        if (y == 64 && z == 0 && x >= 0 && x < 4)
            return 1;
        if (y == 64 && z == 0 && x == 4)
            return 2;
        if (y == 65 && z == 0 && x > 4 && x < 8)
            return 1;
        if (y == 65 && z == 0 && x == 8)
            return 7;
        if (y == 65 && x == 8 && z > 0)
            return 0;
        return std::nullopt;
    };
    cart.tracker.SetPredictionTerrain(std::move(terrain));
    const auto route = [](double way) -> glm::dvec3 {
        if (way < 8.5) {
            const double up = std::clamp(way - 4.0, 0.0, 1.0);
            return {way, 64.35 + up, 0.5};
        }
        return {8.5, 65.35, 0.5 + way - 8.5};
    };
    const auto tilt = [&](float partial) {
        return cart.script("variable.rail_rotation.z", partial);
    };
    const auto yaw = [&](float partial) {
        return static_cast<double>(std::lerp(cart.actor.prevRailYaw, cart.actor.railYaw, partial));
    };
    double way = 0.5;
    const auto drive = [&](int) {
        way += 0.1;
        cart.tracker.Move(id, route(way), 0, 0, 0, true);
    };
    drive(0);
    cart.tick();
    ASSERT_TRUE(cart.actor.onRail);
    EXPECT_EQ(cart.actor.railYaw, 0.0f);
    EXPECT_LT(cart.largestStep(30, tilt, drive), 1.0);
    EXPECT_EQ(tilt(1.0f), 0.0);
    double steepest = 0.0;
    const auto slope = [&](float partial) {
        steepest = std::max(steepest, std::abs(tilt(partial)));
        return tilt(partial);
    };
    EXPECT_LT(cart.largestStep(30, slope, drive), 1.6);
    EXPECT_NEAR(steepest, std::atan(std::sqrt(0.5)) * 73.0, 0.5) << "the slope of a rising rail";
    EXPECT_LT(cart.largestStep(40, yaw, drive), 4.0);
    EXPECT_NEAR(std::abs(cart.actor.railYaw), 90.0f, 1.0f) << "south";
    EXPECT_NEAR(tilt(1.0f), 0.0, 1e-4);
}

TEST(AnimalPose, ArmorStandsKeepTheirPoseAndWiggle) {
    Animal stand("armor_stand");
    stand.tracker.SetNumber(id, &Actor::standPose, 9);
    stand.tracker.SetVehicleHit(id, 5, {}, {});
    stand.tick();
    EXPECT_EQ(stand.script("variable.armor_stand.pose_index"), 9);
    EXPECT_EQ(stand.script("variable.armor_stand.hurt_time"), 4);
}

TEST(AnimalPose, PaddlesFollowTheRowingAndComeToRest) {
    Animal boat("boat");
    for (const int side : {0, 1}) {
        for (const int axis : {0, 1}) {
            const auto angle = [&](float partial) {
                return static_cast<double>(
                    BoatPaddleAngles(boat.actor, side, partial)[static_cast<size_t>(axis)]);
            };
            const double rest = angle(1.0f);
            float time = 0.0f;
            const double most = boat.largestStep(60, angle, [&](int i) {
                time = i < 40 ? time + 0.02f : 0.0f;
                boat.tracker.SetRowTime(id, side, time);
            });
            EXPECT_LT(most, 0.14) << side << axis;
            EXPECT_NEAR(angle(1.0f), rest, 1e-6);
        }
    }
    boat.tracker.SetRowTime(id, 0, 0.3f);
    boat.tracker.SetRowTime(id, 1, 0.3f);
    boat.tick();
    const auto left = BoatPaddleAngles(boat.actor, 0, 1.0f), right = BoatPaddleAngles(boat.actor, 1, 1.0f);
    EXPECT_NEAR(left[0], -kPi / 3 + (std::sin(-6.0) + 1) / 2 * kPi / 4, 1e-5);
    EXPECT_NEAR(left[1], -kPi / 4 + (std::sin(-5.0) + 1) / 2 * kPi / 2, 1e-5);
    EXPECT_NEAR(right[1], kPi - left[1], 1e-5) << "mirrored";
}

TEST(AnimalPose, ClockAndFrameMakeOneSteadyTime) {
    Animal fish("cod");
    const auto time = [&](float partial) {
        return fish.query("time_stamp", partial) + partial;
    };
    EXPECT_NEAR(fish.largestStep(50, time), 1.0 / 12.0, 1e-3);
}

TEST(AnimalPose, FishFloatWhenTheyLevitate) {
    Animal fish("cod");
    EXPECT_EQ(fish.query("is_levitating"), 0);
    fish.tracker.SetSwingEffect(id, 24, 0, 200);
    fish.tick();
    EXPECT_EQ(fish.query("is_levitating"), 1);
}

TEST(AnimalPose, TheJavaLookKeepsItsAnswers) {
    Animal animal("wolf");
    animal.context.classic = true;
    animal.context.sitAmount = 0.25f;
    animal.context.standAmount = 1.0f;
    for (const std::string query : {"tail_angle", "shake_angle", "is_in_water", "has_rider", "is_grazing"})
        EXPECT_EQ(animal.query(query), 0) << query;
    EXPECT_EQ(animal.query("sit_amount"), 0.25);
    EXPECT_EQ(animal.query("standing_scale"), 1.0);
    EXPECT_EQ(animal.query("model_scale"), 1.0);
}

TEST(AnimalPose, TheServerSetsThePoses) {
    using Key = proto::MetadataDictionaryEntryKey;
    const auto number = [](Key key, int32_t value) {
        proto::MetadataDictionaryEntry entry;
        entry.key = key;
        entry.type = proto::MetadataDictionaryEntryType::Int;
        entry.value.emplace<4>().emplace<3>(value);
        return entry;
    };
    Animal cart("minecart"), boat("boat"), rocket("fireworks_rocket"), goat("goat"), villager("villager_v2");
    handlers::ApplyMetadata(
        cart.tracker, id,
        {number(Key::HurtTime, 10), number(Key::HurtDirection, -1), number(Key::Health, 20)});
    cart.tick();
    EXPECT_EQ(cart.query("hurt_time"), 9);
    EXPECT_EQ(cart.query("hurt_direction"), -1);
    EXPECT_EQ(cart.query("structural_integrity"), 21);

    proto::MetadataDictionaryEntry left;
    left.key = Key::PaddleTimeLeft;
    left.type = proto::MetadataDictionaryEntryType::Float;
    left.value.emplace<4>().emplace<4>(0.3f);
    auto right = left;
    right.key = Key::PaddleTimeRight;
    right.value.emplace<4>().emplace<4>(0.5f);
    handlers::ApplyMetadata(boat.tracker, id, {left, right});
    boat.tick();
    EXPECT_EQ(boat.actor.rowTime[0], 0.3f);
    EXPECT_EQ(boat.actor.rowTime[1], 0.5f);

    proto::MetadataDictionaryEntry pulled;
    pulled.key = Key::MinecartHasDisplay;
    pulled.type = proto::MetadataDictionaryEntryType::Long;
    for (const int64_t actor : {int64_t{-1}, int64_t{12}}) {
        pulled.value.emplace<4>().emplace<8>(actor);
        handlers::ApplyMetadata(rocket.tracker, id, {pulled});
        rocket.tick();
        EXPECT_EQ(rocket.query("is_attached_to_entity"), actor != -1);
    }

    handlers::ApplyMetadata(goat.tracker, id, {number(Key::GoatHornCount, 1)});
    goat.tick();
    EXPECT_EQ(goat.script("variable.goat_has_left_horn"), 1);

    handlers::ApplyMetadata(villager.tracker, id, {number(Key::TradeTier, 3), number(Key::SkinId, 5)});
    villager.tick();
    EXPECT_EQ(villager.query("trade_tier"), 3);
    EXPECT_EQ(villager.query("skin_id"), 5);
}
