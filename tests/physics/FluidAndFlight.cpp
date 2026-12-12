#include "TestWorld.hpp"
void CheckFluidAndFlight() {
    Attributes attr;
    {
        TestWorld world;
        uint8_t fluid = 1;
        world.fn = [&](int, int, int) {
            BlockShape shape;
            shape.fluid = fluid;
            shape.fluidLevel = 1;
            shape.fluidDepth = 0;
            return shape;
        };
        State state;
        state.fallDistance = 20;
        Step(state, Input{}, attr, world);
        CHECK(state.inWater && !state.inLava && state.fallDistance == 0);
        CHECK(state.waterSplashRequest == 1);
        state.waterSplashRequest = 7;
        state.fallDistance = 4;
        Step(state, Input{}, attr, world);
        CHECK(state.inWater && state.fallDistance == 0.005f && state.waterSplashRequest == 7);
        fluid = 2;
        Step(state, Input{}, attr, world);
        CHECK(!state.inWater && state.inLava && state.waterSplashRequest == 7);
        fluid = 1;
        Step(state, Input{}, attr, world);
        CHECK(state.inWater && !state.inLava && state.waterSplashRequest == 1);
        fluid = 0;
        Step(state, Input{}, attr, world);
        CHECK(!state.inWater && !state.inLava && state.waterSplashRequest == 1);

        world.fn = [](int x, int, int) {
            BlockShape shape;
            shape.fluid = x < 1 ? 1 : 2;
            shape.fluidLevel = 1;
            shape.fluidDepth = 0;
            return shape;
        };
        state = {};
        state.x = 1;
        Step(state, Input{}, attr, world);
        CHECK(!state.inWater && state.inLava && !state.waterSplashRequest);

        world.fn = [](int, int y, int) {
            BlockShape shape;
            if (y == 0) {
                shape.fluid = 1;
                shape.fluidLevel = 0.125f;
                shape.fluidDepth = 0;
            }
            return shape;
        };
        state = {};
        state.y = 0.5f;
        Step(state, Input{}, attr, world);
        CHECK(state.inWater && state.waterSplashRequest == 1);
    }

    {
        TestWorld honey;
        bool wet = false;
        bool secondContact = false;
        honey.fn = [&](int x, int y, int z) {
            BlockShape shape;
            shape.honey = (x == 0 || (secondContact && x == 1)) && y == 0 && z == 0;
            if (wet && shape.honey) {
                shape.fluid = 1;
                shape.fluidLevel = 1;
            }
            return shape;
        };
        Input input;
        input.gravity.hasGravity = false;
        State state;
        state.x = 1.25;
        state.y = 1;
        state.z = 0.5;
        state.vy = -0.5;
        state.fallDistance = 10;
        Step(state, input, attr, honey);
        CHECK(state.vy == static_cast<double>(-0.12f) && state.fallDistance == 0);
        state = {};
        wet = true;
        state.x = 1.25;
        state.y = 0.5;
        state.z = 0.5;
        state.vy = -0.5;
        Step(state, input, attr, honey);
        CHECK(state.inWater && state.vy < -0.12f);
        wet = false;
        state = {};
        state.x = state.z = 0.5;
        state.vx = 0.1f;
        Step(state, input, attr, honey);
        CHECK(Near(state.vx, 0.0364, 1e-8));
        secondContact = true;
        state = {};
        state.x = 0.95;
        state.z = 0.5;
        state.vx = 0.1f;
        Step(state, input, attr, honey);
        CHECK(Near(state.vx, 0.01456, 1e-8));
    }

    {
        TestWorld empty;
        empty.fn = [](int, int, int) {
            return BlockShape{};
        };
        Input input;
        input.jump = true;
        input.gravity.hasGravity = false;
        State state;
        state.onGround = true;
        state.x = 2;
        state.z = -3;
        Attributes custom;
        custom.jumpHeight = 0;
        Step(state, input, custom, empty);
        CHECK(state.y == 0);
        CHECK(state.previousJumpPosition.x == 2 && state.previousJumpPosition.y == 0 &&
              state.previousJumpPosition.z == -3);
        state = {};
        state.onGround = true;
        custom.jumpHeight = 0.125f;
        Step(state, input, custom, empty);
        CHECK(state.y == 0.125f);
        empty.fn = [](int, int y, int) {
            BlockShape shape;
            if (y == -1)
                shape.jumpProperties = uint64_t{1} << 43;
            return shape;
        };
        state = {};
        state.onGround = true;
        Step(state, input, custom, empty);
        CHECK(state.y == static_cast<double>(0.125f * 0.6f));
        state = {};
        state.onGround = true;
        input.gravity.overScaffolding = true;
        input.gravity.descendThroughBlock = true;
        Step(state, input, custom, empty);
        CHECK(state.y == 0 && state.jumpDelay == 0);
        state = {};
        state.onGround = true;
        input.gravity.overScaffolding = false;
        Step(state, input, custom, empty);
        CHECK(state.y == static_cast<double>(0.125f * 0.6f));
    }

    {
        TestWorld empty;
        empty.fn = [](int, int, int) {
            return BlockShape{};
        };
        State state;
        state.vx = 1;
        state.stuckX = std::bit_cast<float>(uint32_t{1});
        Input input;
        input.gravity.hasGravity = false;
        Step(state, input, attr, empty);
        CHECK(state.vx == 0 && state.vy == 0 && state.vz == 0);
        CHECK(state.stuckX == 0 && state.stuckY == 0 && state.stuckZ == 0);
        state = {};
        state.stuckX = 0.25f;
        state.stuckY = 0.05f;
        state.stuckZ = 0.25f;
        state.restitution = bds::Float3{1, 2, 3};
        Step(state, input, attr, empty);
        CHECK(state.vx == static_cast<double>(0.91f));
        CHECK(state.vy == 2 && state.vz > 2.72 && state.vz < 2.74);

        TestWorld web;
        web.fn = [](int, int, int) {
            BlockShape shape;
            shape.web = true;
            return shape;
        };
        state = {};
        state.fallDistance = 10;
        Step(state, input, attr, web);
        CHECK(state.stuckX == 0.25f && state.stuckY == 0.05f && state.stuckZ == 0.25f);
        CHECK(state.fallDistance == 0);
        TestWorld supportedWeb;
        supportedWeb.fn = [](int, int y, int) {
            if (y < 0)
                return Full();
            BlockShape shape;
            shape.web = true;
            return shape;
        };
        state = {};
        state.onGround = true;
        state.vx = 1;
        state.stuckX = state.stuckZ = 0.25f;
        state.stuckY = 0.05f;
        input.sneak = true;
        Step(state, input, attr, supportedWeb);
        CHECK(state.x > 0.2 && state.vx == 0);
        input.sneak = false;
        input.flying = true;
        state = {};
        Step(state, input, attr, web);
        CHECK(state.stuckX == 0.25f && state.stuckY == 0.05f && state.stuckZ == 0.25f);
        input.creativeFlight = true;
        state = {};
        Step(state, input, attr, web);
        CHECK(state.stuckX == 0 && state.stuckY == 0 && state.stuckZ == 0);
        web.ready = [](int, int) {
            return false;
        };
        state = {};
        input.flying = false;
        input.creativeFlight = false;
        Step(state, input, attr, web);
        CHECK(state.stuckX == 0 && state.stuckY == 0 && state.stuckZ == 0);
    }

    {
        TestWorld empty;
        empty.fn = [](int, int, int) {
            return BlockShape{};
        };
        State state;
        Attributes effects;
        effects.levitation = 1;
        Step(state, Input{}, effects, empty);
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(state.vy)) == 0x3c20902e);
        state = {};
        Input input;
        input.gravity.hasGravity = false;
        Step(state, input, attr, empty);
        CHECK(state.vy == 0);
        state = {};
        input.gravity.hasGravity = true;
        input.gravity.inScaffolding = true;
        input.gravity.descendThroughBlock = true;
        Step(state, input, attr, empty);
        CHECK(state.vy == 0);
        state = {};
        state.vy = -0.42f;
        state.fallDistance = 11.25f;
        effects = {};
        effects.slowFalling = true;
        Step(state, Input{}, effects, empty);
        CHECK(state.fallDistance == 0);
        state = {};
        state.fallDistance = 11.25f;
        input = {};
        input.flying = true;
        Step(state, input, attr, empty);
        CHECK(state.fallDistance == 0);
    }

    {
        // Native ordinary tick order is jump, movement/collision, levitation, gravity, drag.
        // Slow Falling therefore does not replace gravity during upward jump travel, or
        // after a floor/ceiling collision has resolved the vertical velocity to zero.
        TestWorld ground;
        ground.fn = [](int, int y, int) {
            return y == 0 ? Full() : BlockShape{};
        };
        State normal;
        normal.x = normal.z = 0.5;
        normal.y = 1;
        normal.onGround = true;
        Step(normal, Input{}, attr, ground);
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(normal.vy)) == 0xbda0902e);
        State slow = normal;
        Attributes slowAttributes;
        slowAttributes.slowFalling = true;
        Input jump;
        jump.jump = true;
        CHECK(Step(normal, jump, attr, ground));
        CHECK(Step(slow, jump, slowAttributes, ground));
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(slow.vy)) == 0x3eaa9930);
        CHECK(normal.y == slow.y && normal.vy == slow.vy);
        for (int frame = 0; frame < 5; ++frame) {
            Step(normal, Input{}, attr, ground);
            Step(slow, Input{}, slowAttributes, ground);
            CHECK(normal.y == slow.y && normal.vy == slow.vy);
        }
        Step(normal, Input{}, attr, ground);
        Step(slow, Input{}, slowAttributes, ground);
        CHECK(slow.vy < 0 && slow.vy > normal.vy && slow.fallDistance == 0);

        State landing;
        landing.x = landing.z = 0.5;
        landing.y = 1.1;
        landing.vy = -0.2f;
        landing.fallDistance = 4;
        Step(landing, Input{}, slowAttributes, ground);
        CHECK(landing.onGround && Near(landing.y, 1, 0.000001));
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(landing.vy)) == 0xbda0902e);
        CHECK(landing.fallDistance == 0);

        TestWorld ceiling;
        ceiling.fn = [](int, int y, int) {
            return y == 0 || y == 3 ? Full() : BlockShape{};
        };
        State blocked = landing;
        CHECK(Step(blocked, jump, slowAttributes, ceiling));
        CHECK(blocked.verticalCollision && !blocked.onGround && Near(blocked.y, 1.2, 0.000001));
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(blocked.vy)) == 0xbda0902e);

        State levitating = landing;
        slowAttributes.levitation = 1;
        CHECK(Step(levitating, jump, slowAttributes, ground));
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(levitating.vy)) == 0x3ead9be5);
    }

    {
        TestWorld fluidWorld;
        uint8_t fluid = 1;
        fluidWorld.fn = [&](int, int, int) {
            BlockShape shape;
            shape.fluid = fluid;
            shape.fluidLevel = 1;
            shape.fluidDepth = 0;
            return shape;
        };
        for (fluid = 1; fluid <= 2; ++fluid) {
            for (const bool jumping : {false, true}) {
                for (const int levitation : {0, 1}) {
                    State normal;
                    normal.y = 10;
                    normal.vy = -0.2f;
                    State slow = normal;
                    Attributes ordinary;
                    ordinary.levitation = levitation;
                    Attributes withSlow = ordinary;
                    withSlow.slowFalling = true;
                    Input input;
                    input.jump = jumping;
                    Step(normal, input, ordinary, fluidWorld);
                    Step(slow, input, withSlow, fluidWorld);
                    CHECK(normal.y == slow.y && normal.vy == slow.vy);
                    CHECK(fluid == 1 ? slow.inWater : slow.inLava);
                }
            }
        }
    }

    {
        TestWorld empty;
        empty.fn = [](int, int, int) {
            return BlockShape{};
        };
        State state;
        state.vx = 100;
        Step(state, Input{}, attr, empty);
        CHECK(state.x == 16.0);
        CHECK(state.vx == 91.0);
        state = {};
        state.vx = 100;
        Input flying;
        flying.flying = true;
        Step(state, flying, attr, empty);
        CHECK(state.x == 16.0);
        CHECK(state.vx > 60.0);
    }

    {
        TestWorld wall;
        wall.fn = [](int x, int, int) {
            return x == 1 ? Full() : BlockShape{};
        };
        State blocked;
        blocked.x = 0.5;
        blocked.vx = 1;
        blocked.collidableMobNear = true;
        State preserved = blocked;
        Input input;
        input.gravity.hasGravity = false;
        Step(blocked, input, attr, wall);
        wall.ready = [](int x, int) {
            return x >= 0;
        };
        Step(preserved, input, attr, wall);
        CHECK(blocked.vx == 0);
        CHECK(preserved.vx == static_cast<double>(0.91f));
        CHECK(blocked.x == preserved.x);
        CHECK(blocked.horizontalCollision && blocked.collision);
        CHECK(preserved.horizontalCollision && preserved.collision);
        CHECK(!blocked.collidableMobNear && !preserved.collidableMobNear);
        wall.ready = {};
        State flying = {};
        flying.onGround = true;
        flying.horizontalCollision = true;
        flying.verticalCollision = true;
        flying.collision = true;
        flying.collidableMobNear = true;
        input = {};
        input.flying = input.noClip = true;
        Step(flying, input, attr, wall);
        CHECK(flying.onGround && flying.horizontalCollision && flying.verticalCollision && flying.collision);
        CHECK(!flying.collidableMobNear);
        input.noClip = false;
        flying.horizontalCollision = flying.verticalCollision = flying.collision = false;
        Step(flying, input, attr, wall);

        CHECK(!flying.onGround && flying.vy > 0);
    }

    {
        TestWorld empty;
        empty.fn = [](int, int, int) {
            return BlockShape{};
        };
        State state;
        state.fallDistance = 11.25f;
        Input gliding;
        gliding.gliding = true;
        gliding.movementEffects.push_back({42, 1, 0});
        Step(state, gliding, attr, empty);
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(state.vx)) == 0x339e264e);
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(state.vy)) == 0xbc1081c3);
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(state.vz)) == 0x3f57a6f1);
        CHECK(std::bit_cast<uint32_t>(state.fallDistance) == 0x3f812104);
        CHECK(state.movementEffects[0].type == -1);
        for (const auto& [level, expected] :
             std::array<std::pair<int, uint32_t>, 2>{{{1, 0x3b40f01e}, {2, 0x3c541312}}}) {
            State lifted;
            lifted.fallDistance = 11.25f;
            Attributes levitation;
            levitation.levitation = level;
            Step(lifted, gliding, levitation, empty);
            CHECK(std::bit_cast<uint32_t>(static_cast<float>(lifted.vy)) == expected);
            CHECK(lifted.x == state.x && lifted.y == state.y && lifted.z == state.z);
            CHECK(lifted.vx == state.vx && lifted.vz == state.vz &&
                  lifted.fallDistance == state.fallDistance);
        }
        gliding.movementEffects.clear();
        gliding.pitch = -30;
        state.yaw = 45;
        Step(state, gliding, attr, empty);
        CHECK(state.previousRotation.pitch == -30 && state.previousRotation.yaw == 45);
    }

    {
        // Glide applies its own drag before collision; the later levitation system
        // acts on the resolved vertical velocity without ordinary vertical drag.
        TestWorld ceiling;
        ceiling.fn = [](int, int y, int) {
            return y == 65 ? Full() : BlockShape{};
        };
        State state;
        state.x = state.z = 0.5;
        state.y = 64.25;
        state.vy = 0.4f;
        Input input;
        input.gliding = true;
        input.gravity.hasGravity = false;
        Attributes levitation;
        levitation.levitation = 1;
        Step(state, input, levitation, ceiling);
        CHECK(state.verticalCollision && !state.onGround);
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(state.vy)) == 0x3c23d70a);
    }

    {
        TestWorld loaded;
        loaded.fn = [](int, int, int) {
            return BlockShape{};
        };
        loaded.ready = [](int x, int) {
            return x == 0;
        };
        State state;
        state.x = 15.5;
        state.z = 8;
        state.y = 500;
        state.vx = 1;
        Input input;
        input.gravity.hasGravity = false;
        Step(state, input, attr, loaded);
        CHECK(state.x < 16);
        CHECK(state.horizontalCollision);
        CHECK(state.vx == static_cast<double>(0.91f));
        loaded.ready = [](int, int) {
            return true;
        };
        Step(state, input, attr, loaded);
        CHECK(state.x > 16);
        CHECK(!state.horizontalCollision);
    }

    {
        TestWorld bounded;
        bounded.fn = [](int, int, int) {
            return BlockShape{};
        };
        bounded.limits = {-64, 320};
        State state;
        state.x = state.z = 8;
        state.y = -103.9f;
        state.vy = -1;
        Input input;
        input.gravity.hasGravity = false;
        Step(state, input, attr, bounded);
        CHECK(state.y == -104);
        CHECK(state.onGround && state.verticalCollision);
        CHECK(state.vy == 0);
    }

    {
        TestWorld complex;
        complex.fn = [](int x, int y, int z) {
            BlockShape shape;
            if (x == 0 && y == 0 && z == 0) {
                shape.boxes.resize(31, Box{-10, 0, 0, -9, 1, 1});
                shape.boxes.push_back({0, 0, 0, 1, 1, 1});
            }
            return shape;
        };
        State state;
        state.x = 1.5;
        state.z = 0.5;
        state.vx = -1;
        Input input;
        input.gravity.hasGravity = false;
        Step(state, input, attr, complex);
        CHECK(state.horizontalCollision);
        CHECK(state.x > 1);
        CHECK(state.vx == 0);
    }

    {
        TestWorld shifted;
        shifted.fn = [](int x, int y, int z) {
            BlockShape shape;
            if (x == 1 && y == 0 && z == 0) {
                shape.boxes.push_back({0.5, 0, 0, 1, 1, 1});
                shape.randomOffset = bds::BlockRandomOffset{};
                shape.randomOffset->axes[0] = {-0.125f, -0.125f, 0};
            }
            return shape;
        };
        State state;
        state.x = -0.5;
        state.z = 0.5;
        state.vx = 1;
        Input input;
        input.gravity.hasGravity = false;
        Step(state, input, attr, shifted);
        CHECK(state.horizontalCollision);
        CHECK(state.x < 0.5);
        CHECK(state.vx == 0);
    }
}
