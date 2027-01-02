#include "client/systems/player/component/shared/ArmorFlyEnabled.hpp"
#include "client/systems/player/component/shared/FlightRequest.hpp"
#include "client/systems/player/component/shared/FlightToggleEnabled.hpp"
#include "client/systems/player/component/shared/Flying.hpp"
#include "client/systems/player/component/shared/ForwardPush.hpp"
#include "client/systems/player/component/shared/GlideRequest.hpp"
#include "client/systems/player/component/shared/Gliding.hpp"
#include "client/systems/player/component/shared/JumpInput.hpp"
#include "client/systems/player/component/shared/Passenger.hpp"
#include "client/systems/player/component/shared/SneakInput.hpp"
#include "client/systems/player/component/shared/Sneaking.hpp"
#include "client/systems/player/component/shared/Spectator.hpp"
#include "client/systems/player/component/shared/SprintInput.hpp"
#include "client/systems/player/component/shared/Sprinting.hpp"
#include "client/systems/player/component/java/ArmorPerks.hpp"
#include "client/systems/player/component/java/Asleep.hpp"
#include "client/systems/player/component/java/AttachedRockets.hpp"
#include "client/systems/player/component/java/BoatPassenger.hpp"
#include "client/systems/player/component/java/HorseJump.hpp"
#include "client/systems/player/component/shared/Immobile.hpp"
#include "client/systems/player/component/java/Landed.hpp"
#include "client/systems/player/component/java/LookPitch.hpp"
#include "client/systems/player/component/java/Player.hpp"
#include "client/systems/player/component/java/ServerGliding.hpp"
#include "client/systems/player/component/java/Terrain.hpp"
#include "client/systems/player/component/java/Vehicle.hpp"
#include "client/systems/player/component/java/VehicleMove.hpp"
#include "client/systems/player/system/java/MovementTick.hpp"
#include "network/java/JavaMovement.hpp"

#include <gtest/gtest.h>
#include <cmath>
#include <cstdio>
#include <entt/entity/registry.hpp>

using namespace perlin::movement;
namespace java = perlin::java;
namespace physics = perlin::physics;
using java::Version;

namespace {
    constexpr Version versions[]{Version::Release189, Version::Release1122, Version::Release1201};
    constexpr Version laterVersions[]{Version::Release1122, Version::Release1201};

    constexpr int kGround = 64;

    // Stone below the ground height and air above.
    struct Plain : physics::World {
        physics::BlockShape Query(int, int y, int) const override {
            physics::BlockShape block;
            if (y < kGround) {
                block.isAir = false;
                block.javaNormalCube = block.javaMaterialSolid = true;
                block.boxes.push_back({0, 0, 0, 1, 1, 1});
            }
            return block;
        }
    };

    struct Keys {
        float forward = 0;
        bool jump = false, sneak = false, sprint = false;
    };

    struct Player {
        Plain plain;
        entt::registry actors;
        entt::entity self = actors.create();
        physics::State& state = actors.emplace<physics::State>(self);
        const MovementSystems& systems;

        explicit Player(Version version) : systems(javaMovement(version)) {
            state.x = state.z = 0.5;
            state.y = kGround;
            state.onGround = true;
            resetComponents(actors, self, JavaPlayer{});
            actors.ctx().insert_or_assign(JavaTerrain{&plain});
        }

        void tick(Keys keys = {}, int times = 1) {
            for (int i = 0; i < times; ++i) {
                actors.remove<FlightRequest, GlideRequest, HorseJumpRequest, Landed, VehicleMove>(self);
                actors.get<JumpInput>(self).update(keys.jump);
                actors.get<SneakInput>(self).update(keys.sneak);
                actors.get<SprintInput>(self).update(keys.sprint);
                actors.emplace_or_replace<StickInput>(self, keys.forward);
                perlin::ecs::run(systems.tick, actors);
                perlin::ecs::run(systems.travel, actors);
            }
        }
        template <class T> bool has() const {
            return actors.all_of<T>(self);
        }
        void board(JavaVehicle::Kind kind) {
            JavaVehicle vehicle;
            vehicle.kind = kind;
            vehicle.driven = true;
            vehicle.steering.forward = true;
            vehicle.runtime = vehicle.spawn = 1;
            vehicle.position = {8.5, kGround, 8.5};
            vehicle.onGround = true;
            vehicle.passengers = 1;
            actors.emplace_or_replace<JavaVehicle>(self, vehicle);
        }
        void fall() {
            state.y = kGround + 40;
            state.vy = -0.5;
            state.onGround = false;
        }
    };

    void checkSprint(Version version) {
        Player player(version);
        player.tick({.forward = 1, .sprint = true});
        EXPECT_TRUE(player.has<Sprinting>()) << "the sprint key starts a sprint";
        const auto& speed = player.actors.get<java::MovementAttribute>(player.self);
        EXPECT_GT(speed.sprintMultiplier, 1.0) << "a sprint raises the speed in the same tick";
        player.tick({.forward = 1}, 598);
        EXPECT_TRUE(player.has<Sprinting>()) << "letting go of the key keeps the sprint";
        player.tick({.forward = 1}, 10);
        EXPECT_EQ(player.has<Sprinting>(), (version != Version::Release189))
            << "only 1.8.9 ends a sprint after thirty seconds";
        player.tick();
        EXPECT_FALSE(player.has<Sprinting>()) << "standing still ends the sprint";
        EXPECT_EQ(speed.sprintMultiplier, 1.0);
    }

    void checkFlight(Version version) {
        Player player(version);
        player.state.onGround = false;
        player.state.y = kGround + 0.2;
        player.actors.emplace<Flying>(player.self);
        player.tick({.sneak = true}, 6);
        EXPECT_FALSE(player.has<Flying>()) << "touching the ground ends the flight";

        Player spectator(version);
        spectator.actors.emplace<Flying>(spectator.self);
        spectator.actors.emplace<Spectator>(spectator.self);
        spectator.tick({.sneak = true}, 6);
        EXPECT_TRUE(spectator.has<Flying>()) << "a spectator flies through the ground";
        EXPECT_LT(spectator.state.y, kGround);
    }

    void checkHorse(Version version) {
        Player player(version);
        player.board(JavaVehicle::Kind::Horse);
        player.tick({.jump = true}, 6);
        EXPECT_FALSE(player.has<HorseJumpRequest>()) << "holding the key only charges the jump";
        player.tick();
        const auto* jump = player.actors.try_get<HorseJumpRequest>(player.self);
        ASSERT_TRUE(jump) << "five ticks charge half a jump";
        EXPECT_EQ(jump->power, 50);
        player.tick();
        EXPECT_FALSE(player.has<HorseJumpRequest>()) << "a jump is sent once";
    }

    void checkSeats(Version version) {
        Player player(version);
        player.board(JavaVehicle::Kind::Other);
        player.actors.emplace<Passenger>(player.self, glm::dvec3{3, 5, 7});
        player.tick({.forward = 1});
        EXPECT_EQ(player.state.x, 3) << "a passenger stays on the seat";
        EXPECT_EQ(player.state.y, 5);
        EXPECT_EQ(player.state.z, 7);

        player.board(JavaVehicle::Kind::Boat);
        player.tick({.forward = 1});
        if (version == Version::Release189) {
            EXPECT_FALSE(player.has<VehicleMove>()) << "1.8.9 leaves its boats to the server";
            EXPECT_EQ(player.state.x, 3);
            return;
        }
        EXPECT_TRUE(player.has<BoatPassenger>()) << "the driver moves the boat";
        EXPECT_TRUE(player.has<VehicleMove>());
        EXPECT_NEAR(player.state.x, 8.5, 1) << "the driver sits in the boat";
        EXPECT_NEAR(player.state.z, 8.5, 1);

        player.actors.emplace<Immobile>(player.self);
        player.tick({.forward = 1});
        EXPECT_FALSE(player.has<VehicleMove>()) << "a driver who watches another entity does not row";
    }

    void checkRest(Version version) {
        Player player(version);
        player.tick({.forward = 1, .sprint = true}, 5);
        player.actors.emplace<Immobile>(player.self);
        player.actors.emplace<Asleep>(player.self);
        const double z = player.state.z;
        player.tick({.forward = 1, .sprint = true});
        EXPECT_EQ(player.state.z, z) << "a sleeping player does not move";
        EXPECT_EQ(player.state.vz, 0);
        EXPECT_FALSE(player.has<Sprinting>());
        if (version == Version::Release1122) {
            EXPECT_EQ(player.state.collisionHeight, 0.2f) << "1.12.2 lies down in the bed";
        }
    }

    TEST(JavaMovement, Elytra) {
        {
            Player player(Version::Release189);
            player.actors.emplace<ArmorFlyEnabled>(player.self);
            player.fall();
            player.tick({.jump = true});
            EXPECT_FALSE(player.has<GlideRequest>()) << "1.8.9 has no elytra";
            EXPECT_FALSE(player.has<Gliding>());
        }
        {
            Player player(Version::Release1122);
            player.fall();
            player.tick({.jump = true});
            EXPECT_FALSE(player.has<GlideRequest>()) << "a start needs an elytra";
            player.actors.emplace<ArmorFlyEnabled>(player.self);
            player.tick({.jump = true});
            EXPECT_FALSE(player.has<GlideRequest>()) << "a held key does not start to glide";
            player.tick();
            player.tick({.jump = true});
            EXPECT_TRUE(player.has<GlideRequest>()) << "1.12.2 waits for the server";
            EXPECT_FALSE(player.has<Gliding>());
            player.actors.emplace<ServerGliding>(player.self);
            player.tick();
            EXPECT_TRUE(player.has<Gliding>()) << "1.12.2 glides when the server says so";
            EXPECT_EQ(player.state.collisionHeight, 0.6f);
        }
        {
            Player player(Version::Release1122);
            player.actors.emplace<ArmorFlyEnabled>(player.self);
            player.fall();
            player.state.vy = 0.1;
            player.tick({.jump = true});
            EXPECT_FALSE(player.has<GlideRequest>()) << "1.12.2 does not start to glide on the way up";
        }
        {
            Player player(Version::Release1201);
            player.actors.emplace<ArmorFlyEnabled>(player.self);
            player.fall();
            player.tick({.jump = true});
            EXPECT_TRUE(player.has<GlideRequest>()) << "1.20.1 glides at once";
            EXPECT_TRUE(player.has<Gliding>());
            player.tick();
            EXPECT_FALSE(player.has<GlideRequest>()) << "the start is sent once";
            EXPECT_TRUE(player.has<Gliding>());
            player.actors.remove<ArmorFlyEnabled>(player.self);
            player.tick();
            EXPECT_FALSE(player.has<Gliding>()) << "taking the elytra off ends the glide";
        }
        {
            Player player(Version::Release1201);
            player.actors.emplace<ArmorFlyEnabled>(player.self);
            player.fall();
            player.state.onClimbable = true;
            player.tick({.jump = true});
            EXPECT_FALSE(player.has<GlideRequest>()) << "1.20.1 does not start to glide on a ladder";
            EXPECT_FALSE(player.has<Gliding>());
        }
        {
            Player player(Version::Release1201);
            player.actors.emplace<ArmorFlyEnabled>(player.self);
            player.actors.emplace<FlightToggleEnabled>(player.self);
            player.actors.emplace<Flying>(player.self);
            player.fall();
            player.tick({.jump = true});
            player.tick();
            player.tick({.jump = true});
            EXPECT_FALSE(player.has<Flying>())
                << "the jump that ends a 1.20.1 flight does not start to glide";
            EXPECT_FALSE(player.has<GlideRequest>());
            EXPECT_FALSE(player.has<Gliding>());
        }
        {
            Player player(Version::Release1201);
            player.actors.emplace<ArmorFlyEnabled>(player.self);
            player.fall();
            player.tick({.jump = true});
            player.board(JavaVehicle::Kind::Other);
            player.actors.emplace<Passenger>(player.self, glm::dvec3{0.5, 40, 0.5});
            player.tick();
            player.actors.remove<JavaVehicle, Passenger>(player.self);
            player.tick();
            EXPECT_FALSE(player.has<Gliding>())
                << "a player who leaves a vehicle in the air does not glide on";
        }
    }
}

TEST(JavaMovement, EveryVersionSprintsFliesRidesAndRests) {
    for (const Version version : versions) {
        checkSprint(version);
        checkFlight(version);
        checkHorse(version);
        checkSeats(version);
        checkRest(version);
    }
}

TEST(JavaMovement, SneakingLowersTheBodySince19) {
    for (const Version version : laterVersions) {
        Player player(version);
        player.tick({.sneak = true});
        EXPECT_LT(player.state.collisionHeight, 1.7f) << "sneaking lowers the body since 1.9";
    }
}

TEST(JavaMovement, OnlyJava1201IsPushedByItsPistons) {
    EXPECT_TRUE(javaMovement(Version::Release1122).afterMove.empty())
        << "only 1.20.1 is pushed by its own pistons";
    EXPECT_FALSE(javaMovement(Version::Release1201).afterMove.empty());
}

// The client of 1.8.9 counts every chunk as loaded when it looks for water.
TEST(JavaMovement, WaterDoesNotWaitForTheChunkBeside) {
    struct Pool : Plain {
        bool loaded = false;
        bool CollisionChunkReady(int x, int) const override {
            return x == 0 || loaded;
        }
        physics::BlockShape Query(int x, int y, int z) const override {
            auto cell = Plain::Query(x, y, z);
            if (y == kGround)
                cell.fluid = 1;
            return cell;
        }
    } pool;
    for (bool ready : {false, true}) {
        pool.loaded = ready;
        Player player(Version::Release189);
        player.state.x = 15.5;
        player.actors.ctx().insert_or_assign(JavaTerrain{&pool});
        player.tick();
        EXPECT_TRUE(player.state.inWater) << "chunk beside loaded: " << ready;
    }
}
