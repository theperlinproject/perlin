#include "client/systems/player/component/bedrock/MovingPlayer.hpp"
#include "client/systems/player/component/shared/SetFlag.hpp"
#include "client/systems/player/DrivenVehicle.hpp"
#include "client/systems/player/VehiclePose.hpp"

#include <gtest/gtest.h>
#include <array>
#include <cmath>
#include <entt/entity/registry.hpp>
#include <vector>

using namespace perlin;
using namespace perlin::movement;
using namespace perlin::movement::vehicle;

namespace {

    struct Floor final : physics::World {
        physics::BlockShape Query(int, int y, int) const override {
            physics::BlockShape shape;
            if (y < 64) {
                shape.boxes.push_back({0, 0, 0, 1, 1, 1});
                shape.isAir = false;
            }
            return shape;
        }
    };

    template <class Kind, class Tick> struct Ride {
        Floor floor;
        entt::registry vehicles;
        entt::entity vehicle = spawn(vehicles, Kind{});
        TickHistory<Tick>& history = vehicles.get<TickHistory<Tick>>(vehicle);
        std::vector<VehiclePose> poses;

        VehiclePose pose() const {
            return poseOf(vehicles, vehicle);
        }
        void tick() {
            drive(vehicles, floor);
            poses.push_back(pose());
            stamp(vehicles, poses.size());
        }
        bool answer(const session::VehicleCorrection& correction) {
            return correct(vehicles, correction, floor);
        }
        // The server's answer that agrees with a tick.
        session::VehicleCorrection confirm(uint64_t tick) const {
            const auto& pose = poses[tick - 1];
            session::VehicleCorrection out{.tick = tick, .onGround = pose.onGround};
            for (int axis = 0; axis < 3; ++axis) {
                out.pos[axis] = static_cast<float>(pose.position[axis]);
                out.delta[axis] = static_cast<float>(pose.velocity[axis]);
            }
            out.rotation[0] = pose.pitch;
            out.rotation[1] = pose.yaw;
            out.angularVelocity = pose.angularVelocity;
            return out;
        }
    };

    using BoatRide = Ride<DrivenBoat, BoatTick>;
    using HorseRide = Ride<DrivenHorse, HorseTick>;

    template <class Ride> void testCorrections(Ride& ride) {
        for (int i = 0; i < 10; ++i) {
            ride.tick();
        }
        const auto before = ride.pose();
        EXPECT_FALSE(ride.answer(ride.confirm(3))) << "a confirmed tick leaves the vehicle alone";
        EXPECT_EQ(ride.pose().position, before.position) << "a confirmed tick keeps the present";
        EXPECT_EQ(ride.pose().velocity, before.velocity);
        EXPECT_EQ(ride.history.ticks.front().tick, 3) << "ticks before the answer are forgotten";
        EXPECT_FALSE(ride.answer({.tick = 1})) << "an answer to a forgotten tick is ignored";
        EXPECT_FALSE(ride.answer({.tick = 50})) << "an answer to an unknown tick leaves the vehicle alone";
        ASSERT_FALSE(ride.history.ticks.empty());
        EXPECT_EQ(ride.history.ticks.front().tick, 3) << "and keeps what is known";
        EXPECT_EQ(ride.history.ticks.back().tick, 10);

        for (int i = 0; i < 5; ++i) {
            ride.tick();
        }
        auto moved = ride.confirm(12);
        moved.pos[0] += 3;
        const auto expected = ride.pose().position.x + 3;
        EXPECT_TRUE(ride.answer(moved)) << "a wrong tick moves the vehicle";
        const auto now = ride.pose();
        EXPECT_NEAR(now.position.x, expected, 1e-3) << "the later ticks are driven again";
        ride.history.ticks.back().after.restore(ride.vehicles, ride.vehicle);
        EXPECT_EQ(ride.pose().position, now.position) << "the history ends at the vehicle";
        EXPECT_NE(before.position, now.position) << "the vehicle travels";
    }

    TEST(VehiclePrediction, TheServerPutsABoatElsewhere) {
        BoatRide ride;
        ride.vehicles.get<Position>(ride.vehicle).y = 64;
        ride.vehicles.get<Velocity>(ride.vehicle).x = 0.25f;
        ride.tick();
        const auto velocity = ride.pose().velocity;
        teleport(ride.vehicles, {12, 70, -3}, 0, 90, false);
        EXPECT_EQ(ride.pose().position, glm::dvec3(12, 70, -3));
        EXPECT_EQ(ride.pose().yaw, 90);
        EXPECT_EQ(ride.pose().velocity, velocity);
        EXPECT_TRUE(ride.history.ticks.empty());
        stamp(ride.vehicles, 1);
        EXPECT_TRUE(ride.history.ticks.empty()) << "a late stamp cannot revive the old trip";
        auto stale = ride.confirm(1);
        stale.pos[0] += 3;
        EXPECT_FALSE(ride.answer(stale));
        EXPECT_EQ(ride.pose().position, glm::dvec3(12, 70, -3))
            << "an answer to the tick before the teleport does not undo it";
    }

    TEST(VehiclePrediction, MissingReplyPreservesEarlierInputsForReplay) {
        BoatRide ride;
        ride.vehicles.get<Position>(ride.vehicle).y = 64;
        ride.tick();
        ride.tick();
        stamp(ride.vehicles, 0);
        ride.tick();
        EXPECT_FALSE(ride.answer({.tick = 2}));
        EXPECT_FALSE(ride.answer({.tick = 4}));
        auto corrected = ride.confirm(1);
        corrected.pos[0] += 3;
        const auto expected = ride.pose().position.x + 3;
        ASSERT_TRUE(ride.answer(corrected));
        EXPECT_NEAR(ride.pose().position.x, expected, 1e-3);
    }

    TEST(VehiclePrediction, HistoryHasALimit) {
        BoatRide ride;
        for (int i = 0; i < 250; ++i) {
            ride.tick();
        }
        EXPECT_EQ(ride.history.ticks.size(), 200) << "the history has a limit";
    }

    TEST(VehiclePrediction, UnsentTickDoesNotHideLaterOnes) {
        BoatRide ride;
        ride.tick();
        stamp(ride.vehicles, 0);
        ride.tick();
        EXPECT_TRUE(ride.answer({.tick = 2, .pos = {5, 64, 5}}))
            << "a tick that was not sent does not hide the later ones";
    }

    TEST(VehiclePrediction, ReplaysWithoutTheOldLeash) {
        BoatRide ride;
        ride.vehicles.get<Position>(ride.vehicle).y = 90;
        ride.vehicles.get<Velocity>(ride.vehicle).x = 0.5f;
        setFlag<Leashed>(ride.vehicles, ride.vehicle, true);
        ride.tick();
        ride.tick();
        setFlag<Leashed>(ride.vehicles, ride.vehicle, false);
        for (int i = 0; i < 6; ++i) {
            ride.tick();
        }
        auto moved = ride.confirm(1);
        moved.pos[0] += 3;
        const double expected = ride.pose().position.x + 3;
        EXPECT_TRUE(ride.answer(moved)) << "a wrong tick moves the leashed boat";
        EXPECT_NEAR(ride.pose().position.x, expected, 1e-3)
            << "a boat freed from its leash is driven again without it";
    }

    TEST(VehiclePrediction, ReplaysAChargedJump) {
        HorseRide ride;
        auto& body = ride.vehicles.get<physics::State>(ride.vehicle);
        body.y = 64;
        body.onGround = true;
        body.bodySize = std::array<float, 2>{1.4f, 1.6f};
        ride.vehicles.get<HorseTraits>(ride.vehicle).jumpStrength = 0.7f;
        auto& rider = ride.vehicles.get<RiderInput>(ride.vehicle);
        rider.jump = true;
        for (int i = 0; i < 6; ++i) {
            ride.tick();
        }
        EXPECT_EQ(ride.pose().position.y, 64) << "a horse waits while the jump is charged";
        rider.jump = false;
        ride.tick();
        const auto leap = ride.pose();
        EXPECT_GT(leap.position.y, 64.3) << "a horse jumps when the key is released";

        auto moved = ride.confirm(2);
        moved.pos[0] += 3;
        EXPECT_TRUE(ride.answer(moved)) << "a wrong tick moves the horse";
        EXPECT_EQ(ride.pose().position.y, leap.position.y) << "the charged jump is driven again";
    }
}

TEST(VehiclePrediction, CorrectsABoat) {
    BoatRide boat;
    boat.vehicles.get<Position>(boat.vehicle).y = 64;
    boat.vehicles.get<RiderInput>(boat.vehicle) = {.forward = 1, .strafe = -0.2f};
    testCorrections(boat);
}

TEST(VehiclePrediction, CorrectsAHorse) {
    HorseRide horse;
    auto& body = horse.vehicles.get<physics::State>(horse.vehicle);
    body.y = 64;
    body.onGround = true;
    body.bodySize = std::array<float, 2>{1.4f, 1.6f};
    horse.vehicles.get<RiderInput>(horse.vehicle).forward = 1;
    horse.vehicles.get<HorseTraits>(horse.vehicle).speed = 0.2f;
    testCorrections(horse);
}
