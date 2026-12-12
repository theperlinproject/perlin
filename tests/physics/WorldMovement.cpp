#include "TestWorld.hpp"
void CheckWorldMovement() {
    Attributes attr;
    TestWorld flat;
    flat.fn = [](int, int y, int) {
        return y < 0 ? Full() : BlockShape{};
    };

    {
        TestWorld slime;
        slime.fn = [](int, int y, int) {
            auto block = y < 0 ? Full() : BlockShape{};
            block.surface = y < 0 ? 1 : 0;
            return block;
        };
        State state;
        state.vy = -0.5f;
        Input input;
        input.gravity.hasGravity = false;
        Step(state, input, attr, slime);
        CHECK(state.vy == static_cast<double>(0.5f));
        CHECK(state.onGround && state.verticalCollision);
        CHECK(!state.restitution);

        state = {};
        state.vy = -0.01f;
        Step(state, input, attr, slime);
        CHECK(state.vy == 0);
        CHECK(state.onGround && state.verticalCollision);
        state = {};
        state.vy = -100;
        Step(state, input, attr, slime);
        CHECK(state.vy == 100);
        state = {};
        state.vy = -0.01f;
        input.sneak = true;
        Step(state, input, attr, slime);
        CHECK(state.vy == 0);
        state = {};
        state.vy = -0.5f;
        input.sneak = false;
        input.flying = true;
        Step(state, input, attr, slime);
        CHECK(state.vy > 0);
        state = {};
        state.y = 10;
        state.restitution = bds::Float3{0.125f, 0.5f, -0.25f};
        input.flying = false;
        Step(state, input, attr, slime);
        CHECK(state.y == 10);
        CHECK(state.vy == 0.5);
        CHECK(!state.restitution);

        slime.fn = [](int x, int y, int) {
            auto block = x == 0 && y == -1 ? Full() : BlockShape{};
            block.surface = 1;
            return block;
        };
        state = {};
        state.x = 1.1;
        state.z = 0.5;
        state.vy = -0.5f;
        Step(state, input, attr, slime);
        CHECK(state.onGround && state.verticalCollision);
        CHECK(state.vy == static_cast<double>(0.5f));
    }

    {
        const double starts[] = {3.3, 100.7, 1234.567, -987.654, 20000.1, -300000.3};
        const float yaws[] = {0, 33.3f, 90, 135.5f, 180, -90, -45.7f};
        for (double ox : starts)
            for (float yaw : yaws) {
                TestWorld wall;
                const int wx = static_cast<int>(std::floor(ox)) + 3,
                          wz = static_cast<int>(std::floor(ox)) + 3;
                wall.fn = [&](int x, int y, int z) {
                    if (y < 0)
                        return Full();
                    return (x >= wx && y < 4) || (z >= wz && y < 4) ? Full() : BlockShape{};
                };
                State s;
                s.x = ox;
                s.z = ox;
                s.yaw = yaw;
                Input in;
                in.forward = 1;
                in.sprint = true;
                Attributes sprintAttributes = attr;
                sprintAttributes.speed *= 1.3f;
                bool inside = false;
                for (int i = 0; i < 160; i++) {
                    if (i % 17 == 5)
                        in.jump = !in.jump;
                    Step(s, in, sprintAttributes, wall);
                    const Box b = BoundingBox(s, false);
                    TestWorld& w = wall;
                    for (int x = wx - 1; x <= wx + 1; x++)
                        for (int z = wz - 1; z <= wz + 1; z++)
                            for (int y = 0; y < 4; y++) {
                                const BlockShape sh = w.Query(x, y, z);
                                for (int k = 0; k < sh.boxes.size(); k++)
                                    if (sh.boxes[k].Offset(x, y, z).Intersects(b))
                                        inside = true;
                            }
                }
                CHECK(!inside);
            }
    }

    {
        State s;
        s.y = 10;
        Input in;
        for (int i = 0; i < 80; i++)
            Step(s, in, attr, flat);
        CHECK(s.onGround);
        CHECK(Near(s.y, 0.0, 1e-6));
    }

    {
        State s;
        s.y = 200;
        Input in;
        for (int i = 0; i < 20; i++)
            Step(s, in, attr, flat);
        double vy = 0, y = 200;
        for (int i = 0; i < 20; i++) {
            y += vy;
            vy = (vy - 0.08) * 0.98;
        }
        CHECK(Near(s.y, y, 1e-3));
    }

    {
        State s;
        Input in;
        in.forward = 1;
        for (int i = 0; i < 60; i++)
            Step(s, in, attr, flat);
        const double z0 = s.z;
        for (int i = 0; i < 20; i++)
            Step(s, in, attr, flat);
        CHECK(Near(s.z - z0, 4.317, 0.02));
        State t;
        in.sprint = true;
        Attributes sprintAttributes = attr;
        sprintAttributes.speed *= 1.3f;
        for (int i = 0; i < 60; i++)
            Step(t, in, sprintAttributes, flat);
        const double t0 = t.z;
        for (int i = 0; i < 20; i++)
            Step(t, in, sprintAttributes, flat);
        CHECK(Near(t.z - t0, 5.612, 0.03));
    }

    {
        State s;
        Input in;
        in.sneak = true;
        in.forward = ProcessMoveInput(1, 0, in.sneak, false).forward;
        for (int i = 0; i < 60; i++)
            Step(s, in, attr, flat);
        const double z0 = s.z;
        for (int i = 0; i < 20; i++)
            Step(s, in, attr, flat);
        CHECK(Near(s.z - z0, 4.317 * 0.3, 0.03));
    }

    {
        State s;
        s.yaw = 90;
        Input in;
        in.forward = 1;
        for (int i = 0; i < 10; i++)
            Step(s, in, attr, flat);
        CHECK(s.x < -0.5);
        CHECK(Near(s.z, 0.0, 1e-6));
        State r;
        Input rin;
        rin.strafe = 1;
        for (int i = 0; i < 10; i++)
            Step(r, rin, attr, flat);
        CHECK(r.x < -0.5);
    }

    {
        State s;
        s.onGround = true;
        Input in;
        in.jump = true;
        double top = 0;
        Step(s, in, attr, flat);
        in.jump = false;
        for (int i = 0; i < 30; i++) {
            top = std::max(top, s.y);
            Step(s, in, attr, flat);
        }
        CHECK(Near(top, 1.2522, 0.002));
    }

    {
        TestWorld wall;
        wall.fn = [](int x, int y, int z) {
            if (y < 0)
                return Full();
            if (z == 3 && y < 3)
                return Full();
            return BlockShape{};
        };
        State s;
        s.x = 0.5;
        s.z = 0.5;
        Input in;
        in.forward = 1;
        in.sprint = true;
        Attributes sprintAttributes = attr;
        sprintAttributes.speed *= 1.3f;
        for (int i = 0; i < 60; i++)
            Step(s, in, sprintAttributes, wall);
        CHECK(s.z <= 3.0 - 0.3 + 1e-6);
        CHECK(s.z > 2.6);
        CHECK(s.horizontalCollision);
    }

    {
        TestWorld steps;
        steps.fn = [](int, int y, int z) {
            if (y < 0)
                return Full();
            if (z == 3 && y == 0)
                return Slab(0.5);
            if (z == 6 && y == 0)
                return Full();
            return BlockShape{};
        };
        State s;
        s.x = 0.5;
        s.z = 0.5;
        Input in;
        in.forward = 1;
        for (int i = 0; i < 70; i++)
            Step(s, in, attr, steps);
        CHECK(s.z > 6.0 - 0.3 - 0.05 || s.z > 5.0);
        CHECK(s.z <= 6.0 - 0.3 + 1e-6);
    }

    {
        TestWorld edge;
        edge.fn = [](int, int y, int z) {
            return (y < 0 && z < 1) ? Full() : BlockShape{};
        };
        State s;
        s.x = 0.5;
        s.z = 0.5;
        s.onGround = true;
        Input in;
        in.forward = 1;
        in.sneak = true;
        for (int i = 0; i < 60; i++)
            Step(s, in, attr, edge);
        CHECK(Near(s.y, 0.0, 1e-6));
        CHECK(s.z < 1.31);
        s = {};
        s.x = s.z = 0.5;
        s.onGround = true;
        in.actorMovementFlags = 0x40;
        for (int i = 0; i < 60; ++i)
            Step(s, in, attr, edge);
        CHECK(s.z > 1.31 && s.y < 0);
    }

    {
        TestWorld water;
        water.fn = [](int, int y, int) {
            BlockShape s;
            if (y < -5)
                return Full();
            s.fluid = 1;
            s.fluidLevel = 0.89f;
            return s;
        };
        State s;
        s.y = 0;
        Input in;
        for (int i = 0; i < 40; i++)
            Step(s, in, attr, water);
        CHECK(s.inWater);
        CHECK(s.vy > -0.1);
    }

    {
        TestWorld water;
        water.fn = [](int, int, int) {
            BlockShape shape;
            shape.fluid = 1;
            shape.fluidLevel = 1;
            shape.fluidDepth = 0;
            return shape;
        };
        State state;
        state.vx = 0.42f;
        state.vy = -0.08f;
        state.vz = 10;
        Attributes enchanted;
        enchanted.waterWalkSpeedEnchant = 3;
        Step(state, Input{}, enchanted, water);
        CHECK(state.inWater);
        CHECK(std::bit_cast<uint32_t>(static_cast<float>(state.vx)) == 0x3e90b8d0);
        state = {};
        Input swimming;
        swimming.swimming = true;
        Step(state, swimming, attr, water);
        CHECK(state.vy == 0);

        State surfaceControl;
        surfaceControl.swimming = true;
        surfaceControl.collisionHeight = static_cast<float>(kCrawlHeight);
        surfaceControl.swimAmount = 1;
        surfaceControl.vy = 0.13f;
        Input positiveLook = swimming;
        positiveLook.lookY = 0.5f;
        Step(surfaceControl, positiveLook, attr, water);
        CHECK(surfaceControl.vy == 0 && surfaceControl.y == 0);
        positiveLook.headInWater = true;
        Step(surfaceControl, positiveLook, attr, water);
        CHECK(surfaceControl.vy > 0 && surfaceControl.y > 0);

        State lookingUp, lookingDown;
        Input jumpUp = swimming, jumpDown = swimming;
        jumpUp.jump = jumpDown.jump = true;
        jumpUp.headInWater = jumpDown.headInWater = true;
        jumpUp.lookY = 0.8f;
        jumpDown.lookY = -0.8f;
        for (int tick = 0; tick < 16; ++tick) {
            Step(lookingUp, jumpUp, attr, water);
            Step(lookingDown, jumpDown, attr, water);
            CHECK(lookingUp.y == lookingDown.y && lookingUp.vy == lookingDown.vy);
        }

        State enteringSwim;
        enteringSwim.y = 193;
        enteringSwim.vy = -0.005f;
        Input entry = jumpUp;
        entry.lookY = 0;
        for (int tick = 1; tick <= 14; ++tick) {
            Step(enteringSwim, entry, attr, water);

            if (tick == 1) {
                CHECK(Near(enteringSwim.y, 193.035, 0.0001));
                CHECK(Near(enteringSwim.vy, 0.028, 0.0000001));
            }
            if (tick == 2) {
                CHECK(Near(enteringSwim.y, 193.035, 0.0001));
                CHECK(enteringSwim.vy == 0);
            }
            if (tick == 8) {
                CHECK(Near(enteringSwim.y, 193.035, 0.0001));
                CHECK(enteringSwim.vy == 0);
            }
        }
        CHECK(Near(enteringSwim.y, 193.36267, 0.001));
        CHECK(Near(enteringSwim.vy, 0.094464, 0.0000001));

        TestWorld surface;
        surface.fn = [](int, int y, int) {
            BlockShape shape;
            if (y <= 0) {
                shape.fluid = 1;
                shape.fluidLevel = 1;
            }
            return shape;
        };
        State headAboveWater;
        headAboveWater.y = 0.65;
        headAboveWater.vy = 0.13f;
        headAboveWater.swimAmount = 1;
        headAboveWater.swimming = true;
        headAboveWater.collisionHeight = static_cast<float>(kCrawlHeight);
        Input surfaceJump = entry;
        surfaceJump.headInWater = false;
        Step(headAboveWater, surfaceJump, attr, surface);

        CHECK(headAboveWater.inWater && headAboveWater.vy == 0);
        CHECK(Near(headAboveWater.y, 0.65, 0.00001));

        TestWorld tunnel;
        tunnel.fn = [](int, int y, int z) {
            if (y < 0 || (z >= 2 && y == 1))
                return Full();
            BlockShape shape;
            shape.fluid = 1;
            shape.fluidLevel = 1;
            return shape;
        };
        State lowPose, standing;
        lowPose.z = standing.z = 0.5;
        Input lowInput, standInput;
        lowInput.forward = standInput.forward = 1;
        lowInput.swimming = true;
        for (int tick = 0; tick < 40; ++tick) {
            Step(lowPose, lowInput, attr, tunnel);
            Step(standing, standInput, attr, tunnel);
        }
        CHECK(lowPose.z > 2.5);
        CHECK(standing.z < 1.71 && standing.horizontalCollision);

        state = {};
        swimming.forward = 1;
        swimming.movementEffects.push_back({42, 1, 1});
        const State beforeBoost = state;
        Step(state, swimming, attr, water);
        CHECK(state.movementEffects[1].type == -1);
        CHECK(state.z > 0.027 && state.z < 0.028);
        State replay = beforeBoost;
        Step(replay, swimming, attr, water);
        CHECK(replay.z == state.z && replay.vz == state.vz);
        CHECK(replay.movementEffects[1].type == state.movementEffects[1].type);

        Attributes stopped;
        stopped.underwaterSpeed = 0;
        state = {};
        swimming.movementEffects.clear();
        Step(state, swimming, stopped, water);
        CHECK(state.z == 0 && state.vz == 0);
        stopped.underwaterSpeed.reset();
        state = {};
        Step(state, swimming, stopped, water);
        CHECK(state.z == 0 && state.vz == 0);
    }

    {
        State s;
        s.y = 20;
        Input in;
        in.flying = true;
        for (int i = 0; i < 20; i++)
            Step(s, in, attr, flat);
        CHECK(Near(s.y, 20.0, 1e-9));
        in.flyUp = true;
        for (int i = 0; i < 20; i++)
            Step(s, in, attr, flat);
        CHECK(s.y > 21.5);
    }

    {
        struct NativeFlightCase {
            float velocity, speed;
            bool hover, creative, up, down, upSlow, downSlow;
            uint32_t expected;
        };
        const NativeFlightCase cases[] = {
#include "../fixtures/flight-control-native.inc"
        };
        for (const auto& c : cases) {
            const float actual = bds::FlyingControl(c.velocity, c.speed, c.hover, c.creative, c.up, c.down,
                                                    c.upSlow, c.downSlow);
            CHECK(std::bit_cast<uint32_t>(actual) == c.expected);
        }
        struct NativeFlightFrictionCase {
            float coefficient;
            std::optional<float> override, airDrag;
            float velocity;
            uint32_t expected;
        };
        const NativeFlightFrictionCase frictionCases[] = {
#include "../fixtures/flight-friction-native.inc"
        };
        for (const auto& c : frictionCases) {
            const float retention = bds::FlyingHorizontalRetention(c.coefficient, c.override, c.airDrag);
            const float actual = bds::DampComponent(c.velocity, retention);
            CHECK(std::bit_cast<uint32_t>(actual) == c.expected);
        }
        float fall = 9;
        CHECK(bds::FlyingVerticalDrag(1, fall) == 0.6f && fall == 0);
        CHECK(bds::FlyingVerticalDrag(1, fall, 0) == 1);
        CHECK(bds::FlyingVerticalDrag(1, fall, 10) == 0);
        CHECK(bds::FlyingVerticalDrag(1, fall, -1) == 1);

        Input flight;
        flight.flying = flight.noClip = flight.creativeFlight = true;
        flight.forward = 1;
        Attributes flightAttr;
        flightAttr.airDrag = 0;
        State original;
        original.y = 20;
        State replay = original;
        for (int tick = 0; tick < 80; ++tick) {
            flight.flyUp = tick < 20;
            flight.flyDownSlow = tick >= 40 && tick < 60;
            Step(original, flight, flightAttr, flat);
            Step(replay, flight, flightAttr, flat);
            CHECK(original.y == replay.y && original.vy == replay.vy);
            CHECK(original.z == replay.z && original.vz == replay.vz);
        }
        flightAttr.flySpeed = flightAttr.verticalFlySpeed = 0;
        original = {};
        original.y = 20;
        flight.flyUp = true;
        Step(original, flight, flightAttr, flat);
        CHECK(original.z == 0 && original.y == 20);
    }
}
