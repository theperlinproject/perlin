#include "world/movement/java/1.8.9/Collision.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include "world/movement/java/1.20.1/Physics.hpp"
#include "world/movement/java/1.20.1/Pistons.hpp"
#include "network/java/JavaMovement.hpp"
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <limits>

using namespace perlin::physics;
using namespace perlin::physics::java189;
using namespace perlin::java;
static int checks = 0;
static void Check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        std::cerr << what << '\n';
        std::abort();
    }
}
struct Terrain : World {
    std::map<std::array<int, 3>, uint16_t> blocks;
    bool ground = true, walls = false, limited = false;
    std::vector<Box> entities;
    bool CollisionChunkReady(int x, int) const override {
        return !limited || x < 1;
    }
    const std::vector<Box>* CollisionEntityBoxes() const override {
        return &entities;
    }
    uint16_t Raw(int x, int y, int z) const {
        if (auto i = blocks.find({x, y, z}); i != blocks.end())
            return i->second;
        if (ground && y == 0)
            return 16;
        if (walls && y > 0 && y < 20 && (x == 2 || z == 5))
            return 16;
        return 0;
    }
    std::map<std::array<int, 3>, uint16_t> modernStates;
    BlockShape Query(int x, int y, int z) const override;
};

BlockShape Terrain::Query(int x, int y, int z) const {
    if (const auto it = modernStates.find({x, y, z}); it != modernStates.end())
        return java1201::Collision(it->second, x, z);

    return LegacyCollision(Raw(x, y, z), x, y, z, [&](int a, int b, int c) {
        return Raw(a, b, c);
    });
}

static State Player(double x = .5, double y = 1, double z = .5) {
    State s;
    s.x = x;
    s.y = y;
    s.z = z;
    s.onGround = true;
    s.vy = -.0784000015258789;
    return s;
}
struct BoatTerrain : World {
    java1201::BoatMedium medium = java1201::BoatMedium::Air;

    BlockShape Query(int x, int y, int z) const override;
};

BlockShape BoatTerrain::Query(int, int y, int) const {
    using java1201::BoatMedium;
    BlockShape block;
    if (medium == BoatMedium::Land && y == -1) {
        block.boxes.push_back({0, 0, 0, 1, 1, 1});
    } else if (y == 0 && medium != BoatMedium::Land && medium != BoatMedium::Air) {
        block.fluid = 1;
        block.fluidLevel = medium == BoatMedium::Water ? 0.375f : 8.f / 9.f;
        block.fluidDepth = medium == BoatMedium::Flowing ? 1 : 0;
    }

    return block;
}

static void TestBoatVectors() {
    using namespace java1201;
    struct Example {
        BoatMedium medium;
        double vx, vy, vz;
        float yaw, turn;
    };

    // The JAR returns these velocities before movement clips them against the floor.
    const Example examples[] = {
        {BoatMedium::Air, 0x1.b877fcap-3, -0x1.47ae13851eb85p-6, -0x1.2e160ap-4, 14.375f, 2.125f},
        {BoatMedium::Submerged, 0x1.a5b1008p-4, -0x1.dc65730675860p-7, -0x1.1d2f28p-6, 13.8125f, 1.5625f},
        {BoatMedium::Flowing, 0x1.b877fcap-3, 0x1.3c36113404ea5p-6, -0x1.2e160ap-4, 14.375f, 2.125f},
        {BoatMedium::Water, 0x1.b877fcap-3, 0x1.025cf2973ca6ep-6, -0x1.2e160ap-4, 14.375f, 2.125f},
        {BoatMedium::Land, 0x1.1f62f28p-3, -0x1.47ae13851eb85p-6, -0x1.2872e4p-5, 14.f, 1.75f},
    };

    BoatTerrain world;
    for (const auto& expected : examples) {
        world.medium = expected.medium;
        auto boat = Player(0, 0, 0);
        boat.vx = 0.25;
        boat.vy = 0.02;
        boat.vz = -0.125;
        boat.yaw = 12.25f;
        BoatMotion motion;
        motion.turn = 1.25f;
        TickBoat(boat, motion, world, {.right = true, .forward = true});

        Check(motion.medium == expected.medium, "boat contact classification");
        Check(boat.vx == expected.vx && boat.vz == expected.vz, "drag and forward thrust");
        Check(motion.previousVerticalSpeed == expected.vy, "boat gravity and buoyancy");
        Check(boat.yaw == expected.yaw && motion.turn == expected.turn, "boat rotational inertia");
    }

    struct Command {
        BoatControls controls;
        double vx, vz;
        float yaw;
        std::array<bool, 2> paddles;
    };

    const Command commands[] = {
        {{.left = true}, 0x1.6dea04p-14, 0x1.47a12cp-8, -1, {false, true}},
        {{.right = true}, -0x1.6dea04p-14, 0x1.47a14ep-8, 1, {true, false}},
        {{.left = true, .right = true}, 0, 0, 0, {false, false}},
        {{.forward = true, .back = true}, 0, 0x1.1eb852p-5, 0, {true, true}},
        {{.back = true}, 0, -0x1.47ae14p-8, 0, {false, false}},
    };

    world.medium = BoatMedium::Air;
    for (const auto& command : commands) {
        auto boat = Player();
        boat.vy = 0;
        BoatMotion motion;
        auto input = command.controls;
        input.noGravity = true;
        TickBoat(boat, motion, world, input);
        Check(boat.vx == command.vx && boat.vy == 0 && boat.vz == command.vz && boat.yaw == command.yaw,
              "independent rowing keys with gravity disabled");
        Check(input.Paddles() == command.paddles, "paddles follow rowing keys");
    }

    BoatMotion motion;
    auto boat = Player(0, 0.2, 0);
    boat.vx = 0.25;
    boat.vy = -0.16;
    TickBoat(boat, motion, world, {});
    world.medium = BoatMedium::Water;
    const auto horizontal = boat.vx;
    TickBoat(boat, motion, world, {});
    Check(boat.y == double(0.375f - 0.5625f) + 0.101 && boat.vy == 0 && boat.vx == horizontal,
          "air to water transition preserves horizontal motion and stops falling");
}

static void TestJavaBoat() {
    Check(java1201::BoatRiderYaw(120, 0) == 105, "passenger positive rotation limit");
    Check(java1201::BoatRiderYaw(-120, 0) == -105, "passenger negative rotation limit");
    Check(java1201::BoatRiderYaw(350, 10) == 350, "passenger view across a full turn");
    Check(java1201::BoatRiderYaw(180, 0) == 255, "passenger view at half turn");

    const auto cow = java1201::PassengerFor("minecraft:cow", false, false);
    const auto animal = java1201::BoatSeat(0, false, false, true, false, cow);
    Check(animal[1] == double(0.04f) && animal[2] == double(-0.6f + 0.2f), "animal in the second seat");
    const auto shulker = java1201::PassengerFor("minecraft:shulker", false, false);
    Check(java1201::BoatSeat(0, false, true, false, true, shulker)[1] == 0.1875, "shulker raft offset");
    Check(java1201::PassengerFor("minecraft:skeleton", false, false).offset == -0.6 &&
              java1201::PassengerFor("minecraft:zombie", true, false).offset == 0 &&
              java1201::PassengerFor("minecraft:piglin", true, false).offset == -0.05,
          "mob riding offsets");

    struct PaddleSample {
        int tick;
        float pitch;
        float left;
        float right;
    };

    constexpr PaddleSample samples[] = {
        {0, -0x1.4f1a6cp-1f, 0x1.525e22p-1f, 0x1.3d882ep+1f},
        {1, -0x1.765416p-1f, 0x1.217a06p-1f, 0x1.49c134p+1f},
        {2, -0x1.becea8p-1f, 0x1.414164p-2f, 0x1.69f78ap+1f},
        {7, -0x1.becea8p-1f, -0x1.920e74p-1f, 0x1.f6a354p+1f},
    };
    for (const auto& sample : samples) {
        const float phase = sample.tick * 0.3926991f;
        const auto left = java1201::PaddleAngles(phase, 0.5f, false);
        const auto right = java1201::PaddleAngles(phase, 0.5f, true);
        Check(left[0] == sample.pitch && left[1] == sample.left, "left paddle model angles");
        Check(right[0] == sample.pitch && right[1] == sample.right, "right paddle model angles");
    }

    const auto solo = java1201::BoatSeat(0, false, false, false, true);
    Check(solo[0] == 0 && solo[1] == double(-0.45f) && solo[2] == 0, "solo boat seat");
    const auto front = java1201::BoatSeat(0, false, false, true, true);
    const auto rear = java1201::BoatSeat(0, false, false, true, false);
    Check(front[2] == double(0.2f) && rear[2] == double(-0.6f), "two boat seats");
    const auto raft = java1201::BoatSeat(90, true, true, false, true);
    Check(raft[0] == double(-0.15f) && raft[1] == double(-0.1f), "rotated chest raft seat");

    Terrain world;
    auto boat = Player();
    java1201::BoatMotion motion;

    java1201::TickBoat(boat, motion, world, {.forward = true});
    Check(boat.onGround && boat.y == 1, "boat hull rests on floor");
    Check(boat.vz > 0 && boat.vx == 0, "boat forward thrust");

    java1201::TickBoat(boat, motion, world, {.left = true});
    Check(boat.yaw == -1 && boat.vx > 0, "boat left paddle turn");

    world.ground = false;
    world.blocks[{0, 0, 0}] = 9 << 4;
    boat = Player(0.5, 0.1, 0.5);
    boat.vy = 0;
    motion = {};
    java1201::TickBoat(boat, motion, world, {});
    Check(!boat.onGround && boat.vy > -0.04, "submerged hull receives buoyancy");

    world.blocks.clear();
    world.blocks[{0, 1, 2}] = 16;
    boat = Player(0.5, 1, 1.3);
    java1201::TickBoat(boat, motion, world, {.forward = true});
    Check(boat.z == 2 - 1.375 / 2 && boat.vz == 0, "boat hull stops at wall without stepping");
}

static void TestModernInputVectors() {
    // Exact double components from the 1.20.1 client, before the final drag.
    struct Example {
        float forward;
        float right;
        float yaw;
        float speed;
        double x;
        double z;
    };

    constexpr Example examples[] = {
        {1, 0, 0, 0.1f, 0, 0x1.916873978d500p-4},
        {1, 1, 39, 0.1f, -0x1.975a687dac78cp-4, 0x1.56bf80bfcdcd4p-7},
        {1, 1, -127, 0.02f, 0x1.447cfba6075e6p-6, 0x1.6cfe87cd3adc4p-9},
        {0.0002f, 0, 0, 0.1f, 0, 0},
        {0.0004f, 0, 0, 0.1f, 0, 0x1.48d55b85688a0p-15},
        {1, -1, 33, 0.13f, 0x1.baedb07e286acp-6, 0x1.046b662b99294p-3},
    };

    Terrain world;
    for (const auto& example : examples) {
        auto state = Player();
        state.yaw = example.yaw;

        Controls controls;
        controls.speed = example.speed;
        controls.forward = example.forward;
        controls.strafe = example.right;
        java1201::Tick(state, controls, {}, world);

        constexpr float drag = 0.6f * 0.91f;
        Check(state.vx == example.x * drag, "modern input X component after friction");
        Check(state.vz == example.z * drag, "modern input Z component after friction");

        const bool moved = example.x * example.x + example.z * example.z > 1e-7;
        Check(state.x == 0.5 + (moved ? example.x : 0), "modern horizontal X displacement");
        Check(state.z == 0.5 + (moved ? example.z : 0), "modern horizontal Z displacement");
    }
}

static void TestModernEdges() {
    Terrain world;
    world.ground = false;
    world.entities.push_back({1, 1, 1, 2, 3, 2});

    // Raw displacements from the 1.20.1 client before its minimum movement check.
    constexpr double radius = 0.6f / 2.0;
    constexpr double correction = 0x1.ad7f29c000000p-25;
    constexpr double samples[][4] = {
        {0.0, 0.4, 0, 0},
        {5e-8, 0.4, -correction, correction},
        {2e-7, 0x1.9999980000000p-3, 0.4, -0.4},
    };

    for (const auto& [overlap, grazing, positive, negative] : samples) {
        const double left = 1 - radius + overlap;
        const double right = 2 + radius - overlap;
        const auto parallel = Body(Player(0.5, 1, left));
        const auto fromLeft = Body(Player(left, 1, 1.5));
        const auto fromRight = Body(Player(right, 1, 1.5));
        Check(java1201::Sweep(world, parallel, 0.4, 0, 0).x == grazing, "grazing a voxel face");
        Check(java1201::Sweep(world, fromLeft, 0.4, 0, 0).x == positive, "positive voxel sweep");
        Check(java1201::Sweep(world, fromRight, -0.4, 0, 0).x == negative, "negative voxel sweep");
    }

    world.entities.clear();
    world.modernStates[{1, 1, 0}] = 2029;
    const auto body = Body(Player(0.4, 1, 0.5));
    const auto clipped = java1201::Sweep(world, body, 0.1, 0, 0);
    Check(clipped.box.x1 == 0.75, "east piston rod reaches outside its owning cell");

    world.modernStates.clear();
    const auto distant = Body(Player(16777216.5, 1, 0.5));
    world.entities.push_back({16777217, 1, 0, 16777218, 2, 1});
    Check(java1201::Sweep(world, distant, 0.5, 0, 0).box.x1 == 16777217, "double precision entity contact");
}

static void TestModernCorners() {
    Terrain world;
    world.blocks[{1, 1, 1}] = 16;
    world.blocks[{1, 2, 1}] = 16;

    // Sweeps of a 0.6f-wide player against the same two-block corner in the client JAR.
    constexpr double clipped = 0x1.9999980000000p-3;
    constexpr double sweeps[][4] = {
        {0.3, 0.4, clipped, 0.4},
        {0.4, 0.3, 0.4, clipped},
        {0.4, 0.4, 0.4, clipped},
    };

    for (const auto& [x, z, expectedX, expectedZ] : sweeps) {
        auto state = Player();
        state.vx = x;
        state.vz = z;
        java1201::Tick(state, {}, {}, world);

        Check(state.x == 0.5 + expectedX && state.z == 0.5 + expectedZ, "modern collision axis order");
        Check(state.horizontalCollisionX == (x != expectedX), "modern corner X contact");
        Check(state.horizontalCollisionZ == (z != expectedZ), "modern corner Z contact");
        Check(state.onGround && state.y == 1, "modern corner ground contact");
    }

    world.blocks.clear();
    world.blocks[{1, 1, 0}] = 44 << 4;
    auto state = Player();
    state.vx = 0.4;
    java1201::Tick(state, {}, {}, world);
    Check(state.y == 1.5 && state.x == 0.9 && state.onGround, "modern step onto a lower slab");

    world.blocks[{0, 3, 0}] = 16;
    state = Player();
    state.vx = 0.4;
    java1201::Tick(state, {}, {}, world);
    Check(state.x == 0.5 + clipped && state.y == 1, "modern step blocked by low ceiling");
}

static void TestModernSprint() {
    auto state = Player();
    bool sprinting = false;
    int tapTicks = 0;
    java1201::SprintInput input;
    input.forward = 1;

    java1201::UpdateSprint(state, input, sprinting, tapTicks);
    Check(!sprinting && tapTicks == 7, "modern sprint first tap");
    input.forward = 0;
    java1201::UpdateSprint(state, input, sprinting, tapTicks);
    input.forward = 1;
    java1201::UpdateSprint(state, input, sprinting, tapTicks);
    Check(sprinting, "modern sprint second tap");

    input.previousForward = true;
    for (int tick = 0; tick < 650; ++tick)
        java1201::UpdateSprint(state, input, sprinting, tapTicks);

    Check(sprinting, "modern sprint continues while moving");
    input.forward = 0.3f;
    java1201::UpdateSprint(state, input, sprinting, tapTicks);
    Check(sprinting, "reduced forward impulse while already sprinting");
    state.horizontalCollision = true;
    java1201::UpdateSprint(state, input, sprinting, tapTicks);
    Check(!sprinting, "blocking wall ends sprint");

    state.horizontalCollision = false;
    input.forward = 1;
    input.key = true;
    input.enoughFood = false;
    java1201::UpdateSprint(state, input, sprinting, tapTicks);
    Check(!sprinting, "hunger blocks sprint");
}

static void TestModernBlockShapes() {
    const auto slab = java1201::Collision(11021, 0, 0);
    Check(slab.fluid == 1 && slab.fluidLevel == 8.f / 9.f && slab.boxes.size() == 1,
          "waterlogged slab keeps liquid and collision");
    Check(slab.boxes.front().y0 == 0.5 && !java1201::Collision(11022, 0, 0).fluid, "dry slab variant");
    Check(java1201::Collision(5772, 0, 0).Empty(), "thin snow has no collision");
    Check(java1201::Selection(5772, 0, 0).front().y1 == 0.125, "thin snow has an outline");
    Check(java1201::Collision(5817, 0, 0).boxes.front().y1 == 1.5, "fence collision");
    Check(java1201::Collision(12800, 0, 0).friction == 0.989f, "blue ice friction");
    Check(java1201::Collision(19304, 0, 0).speedFactor == 0.4f, "honey slowdown");
    Check(java1201::Collision(12804, 0, 0).boxes.front().x0 == 0.15625, "bamboo origin offset");
    Check(java1201::Collision(12804, 17, -2).boxes.front().x0 != 0.15625, "bamboo position offset");
}

static void TestRestoredBlocks() {
    // Measured with the 1.20.1 voxel intersection used after prediction acknowledgement.
    const std::array<std::pair<double, bool>, 5> examples{{
        {-2e-7, false},
        {0.0, false},
        {5e-8, false},
        {2e-7, true},
        {0.25, true},
    }};

    for (const auto& [overlap, expected] : examples) {
        const auto player = Player(1 - kHalfWidth + overlap, 0, 0.5);
        Check(java1201::OverlapsBlock(player, 1, 1, 0, 0, false, false) == expected,
              "restored block intersection threshold");
    }

    auto player = Player(0.5, 0, 0.5);
    Check(!java1201::OverlapsBlock(player, 5772, 0, 0, 0, false, false),
          "a restored outline without collision cannot move the player");
    Check(java1201::OverlapsBlock(player, 11021, 0, 1, 0, false, false),
          "standing player overlaps the upper slab");
    player.collisionHeight = 1.5f;
    Check(!java1201::OverlapsBlock(player, 11021, 0, 1, 0, false, false),
          "crouched player just fits under the upper slab");
    Check(!java1201::OverlapsBlock(player, 20943, 0, 0, 0, false, false),
          "powder snow accepts an ordinary player");
    player.fallDistance = 3;
    Check(java1201::OverlapsBlock(player, 20943, 0, 0, 0, false, false),
          "powder snow can stop a falling player");

    player.vx = 0.125;
    player.vz = -0.5;
    ApplyPositionCorrection(player, 10, 65, 12, 7);
    Check(player.vx == 0.125 && player.vy == -0.0784000015258789 && player.vz == -0.5,
          "restoring a predicted block preserves velocity");
}

static void TestModernContacts() {
    Terrain world;
    world.ground = false;
    auto& block = world.modernStates[{0, 0, 0}];
    block = 20943;
    java1201::TravelInput travel;
    auto state = Player();
    java1201::Tick(state, {}, travel, world);
    Check(state.y < 1 && state.stuckY == 1.5f, "powder snow without boots");

    travel.leatherBoots = true;
    state = Player();
    java1201::Tick(state, {}, travel, world);
    Check(state.y == 1 && state.onGround, "leather boots support player on powder snow");

    Controls sneak;
    sneak.sneak = true;
    java1201::Tick(state, sneak, travel, world);
    Check(state.y < 1 && !state.onGround, "sneak to enter powder snow");

    state = Player();
    state.fallDistance = 3;
    state.onGround = false;
    state.vy = -0.5;
    java1201::Tick(state, {}, {}, world);
    Check(state.y == double(0.9f) && state.onGround, "powder snow cushions a long fall");

    block = 18232;
    state = Player();
    java1201::Tick(state, {}, {}, world);
    Check(state.y == 1 && state.onGround, "scaffolding supports player from above");
    java1201::Tick(state, sneak, {}, world);
    Check(state.y < 1 && !state.onGround, "descend through scaffolding");
    const double inside = state.y;
    java1201::Tick(state, sneak, {}, world);
    Check(state.y < inside, "sneak on scaffolding differs from ladder");

    block = 19304;
    state = Player(1.25, 0.8, 0.5);
    state.onGround = false;
    state.vy = -0.25;
    state.vz = 0.1;
    java1201::Tick(state, {}, {}, world);
    Check(state.fallDistance == 0 && state.vy == (-0.05 - 0.08) * 0.98f, "honey side slide");
    Check(state.vz == (0.1 * 0.2) * 0.91f, "honey horizontal slide");

    for (const auto& [id, factor] : std::array{std::pair{18434, 0.8f}, std::pair{2004, 0.25f}}) {
        block = id;
        state = Player(0.5, 0.5, 0.5);
        state.onGround = false;
        java1201::Tick(state, {}, {}, world);
        state.vx = 0.1;
        java1201::Tick(state, {}, {}, world);
        Check(state.x == 0.5 + 0.1 * factor && state.vx == 0, "delayed bush or web slowdown");
    }
}

static void TestModernTrajectory() {
    struct Frame {
        double x, y, z;
        double vx, vy, vz;
        bool grounded;
    };
    static constexpr Frame frames[] = {
#include "../1.20.1/java1201_trajectory.inc"
    };
    static_assert(std::size(frames) == 32);

    Terrain world;
    world.entities.push_back({-5, 1, 4, 5, 4, 5});
    auto state = Player();

    for (size_t tick = 0; tick < std::size(frames); ++tick) {
        Controls input;
        input.sprint = tick >= 4 && tick < 14;
        input.speed = input.sprint ? 0.13f : 0.1f;
        input.jump = tick == 6;
        input.forward = tick < 20 ? 1 : 0;
        input.strafe = tick >= 12 && tick < 22 ? 1 : 0;
        java1201::Tick(state, input, {}, world);

        const auto& expected = frames[tick];
        const bool position = state.x == expected.x && state.y == expected.y && state.z == expected.z;
        const bool velocity = state.vx == expected.vx && state.vy == expected.vy && state.vz == expected.vz;
        if (!position || !velocity || state.onGround != expected.grounded)
            std::cerr << "Divergence at movement tick " << tick << '\n';

        Check(position, "movement trace position");
        Check(velocity, "movement trace velocity");
        Check(state.onGround == expected.grounded, "movement trace ground contact");
    }
}

static void TestModernEscape() {
    Terrain world;
    world.modernStates[{0, 1, 0}] = 1;
    auto state = Player(0.05, 1, 0.5);
    java1201::Tick(state, {}, {}, world);
    Check(state.x == -0.05 && state.z == 0.5, "escape stone toward west by exactly 0.1");

    world.modernStates[{0, 1, 0}] = 519;
    state = Player(0.05, 1, 0.5);
    java1201::Tick(state, {}, {}, world);
    Check(state.x == 0.05 && state.z == 0.5, "glass has full collision without suffocation");

    world.modernStates[{0, 1, 0}] = 5851;
    state = Player(0.05, 1.875, 0.5);
    java1201::Tick(state, {}, {}, world);
    Check(state.x == 0.05 && state.z == 0.5, "soul sand surface allows contact");

    state = Player(0.05, 1.85, 0.5);
    java1201::Tick(state, {}, {}, world);
    Check(state.x == -0.05 && state.z == 0.5, "soul sand beneath its surface pushes the player out");
}

static void TestModernPoseTransitions() {
    Terrain world;
    world.entities.push_back({1, 2.5, 0, 2, 3, 1});
    auto state = Player();
    state.collisionHeight = 1.5f;
    state.vx = 0.4;
    java1201::Tick(state, {}, {}, world);
    Check(state.x == 0.9 && state.collisionHeight == 1.5f, "release sneak while entering low gap");

    state = Player();
    state.vx = 0.4;
    Controls sneak;
    sneak.sneak = true;
    java1201::Tick(state, sneak, {}, world);
    Check(state.x == 1 - kHalfWidth && state.collisionHeight == 1.5f, "crouch after first sweep");

    world.entities.clear();
    world.modernStates[{0, 2, 0}] = 1;
    world.modernStates[{1, 2, 0}] = 11022;
    state = Player();
    state.collisionHeight = 0.6f;
    state.swimming = true;
    java1201::Tick(state, {}, {}, world);
    Check(!state.swimming && state.crawling && state.collisionHeight == 0.6f, "leave water in tunnel");
    state.vx = 1;
    java1201::Tick(state, {}, {}, world);
    Check(!state.crawling && state.collisionHeight == 1.5f, "expand to crouch under upper slab");
    state.vx = 1;
    java1201::Tick(state, {}, {}, world);
    Check(state.collisionHeight == 1.8f, "stand on leaving the slab");

    world = Terrain{};
    for (const double overlap : {5e-8, 2e-7}) {
        world.entities = {{0, 1.0 + double(1.8f) - overlap, 0, 1, 4, 1}};
        state = Player();
        state.collisionHeight = 1.5f;
        java1201::Tick(state, {}, {}, world);
        Check(state.collisionHeight == (overlap < 1e-7 ? 1.8f : 1.5f), "pose clearance at entity face");
    }

    world.entities = {{0, 1.5, 0, 1, 3, 1}};
    state = Player();
    state.collisionHeight = 1.5f;
    java1201::Tick(state, {}, {}, world);
    Check(state.collisionHeight == 1.5f, "preserve pose when all candidates intersect");

    world.entities.clear();
    world.blocks[{0, 2, 0}] = 9 << 4;
    state = Player();
    Controls sprint;
    sprint.sprint = true;
    java1201::Tick(state, sprint, {}, world);
    Check(state.inWater && !state.swimming, "water at eyes alone cannot start swimming");

    world.blocks[{0, 1, 0}] = 9 << 4;
    java1201::Tick(state, sprint, {}, world);
    Check(state.swimming && state.collisionHeight == 0.6f, "swim with feet and eyes underwater");
    world.blocks[{0, 2, 0}] = 16;
    java1201::Tick(state, {}, {}, world);
    Check(!state.swimming && state.crawling && java1201::Underwater(state, world),
          "retain low eye height underwater after sprint ends");
}

static void TestModernEnchantedTravel() {
    Terrain world;
    auto normal = Player();
    auto enchanted = normal;
    Controls controls;
    controls.sneak = true;
    controls.forward = 1;
    java1201::TravelInput travel;
    travel.swiftSneak = 3;
    java1201::Tick(normal, controls, {}, world);
    java1201::Tick(enchanted, controls, travel, world);
    Check(enchanted.z > normal.z, "swift sneak increases crouched movement");

    world.modernStates[{0, 0, 0}] = 5851;
    normal = Player(0.5, 0.875, 0.5);
    normal.vz = 0.1;
    enchanted = normal;
    travel.soulSpeed = true;
    java1201::Tick(normal, {}, {}, world);
    java1201::Tick(enchanted, {}, travel, world);
    Check(enchanted.vz > normal.vz && normal.vz > 0, "soul speed bypasses soul sand drag");
}

static void TestModernFlightAndLava() {
    Terrain world;
    world.ground = false;
    auto state = Player(0.5, 3, 0.5);
    state.onGround = false;
    state.vy = 0;

    Controls controls;
    controls.jump = true;
    controls.forward = 1;
    controls.flying = true;
    controls.sprint = true;
    java1201::Tick(state, controls, {}, world);
    Check(state.y == 3 + double(3.f * controls.flySpeed), "flight ascent");
    Check(state.vy == double(3.f * controls.flySpeed) * 0.6, "flight vertical drag");
    Check(state.z == 0.5 + double(0.98f) * double(0.1f), "sprint flight speed");

    world.blocks[{0, 3, 1}] = 16;
    controls.noClip = true;
    state.vz = 1;
    java1201::Tick(state, controls, {}, world);
    Check(state.z > 1 && !state.collision, "spectator passes through wall");

    world.blocks.clear();
    world.blocks[{0, 3, 0}] = 11 << 4;
    state = Player(0.5, 3, 0.5);
    state.vy = 0;
    state.onGround = false;
    java1201::Tick(state, {}, {}, world);
    Check(state.inLava && state.vy == -0.02, "deep lava gravity");
    state.y = 3.75;
    state.hasBox = false;
    state.vy = 0;
    java1201::Tick(state, {}, {}, world);
    Check(state.inLava && state.vy == -0.025, "shallow lava gravity");
}

static void TestModernKnockback() {
    using namespace java1201;
    struct Example {
        bool ground;
        double resistance;
        double strength;
        double x;
        double z;
        Velocity expected;
    };

    constexpr Example cases[] = {
        {true, 0, 0.5, 0, -1, {0.0625, 0.375, 0.3125}},
        {false, 0, 1, 1, 0, {-0.9375, -0.25, -0.1875}},
        {true, 0.25, 0.5, 0, -1, {0.0625, 0.25, 0.1875}},
        {true, 1, 0.5, 1, 0, {0.125, -0.25, -0.375}},
        {true, 0.5, 0.4f, 1, 0, {-0x1.19999ap-3, 0x1.333334p-4, -0.1875}},
        {true, 0.125, 1.5, 0.5, -0.75, {-0x1.54c22f24ea145p-1, 0.4, 0x1.cf2346b75f1e8p-1}},
    };
    constexpr Velocity initial{0.125, -0.25, -0.375};
    for (const auto& test : cases) {
        const auto motion =
            LivingKnockback(initial, test.ground, test.resistance, test.strength, test.x, test.z);
        Check(motion == test.expected, "client knockback vector");
    }

    Check(ObjectKnockback(initial, 2, 0) == Velocity{0.125, -0.15, 0.625}, "object push is additive");
}

static void TestModernAttacks() {
    using namespace java1201;
    auto state = Player();
    AttackInput input;
    input.charged = true;
    input.speed = 0.1f;
    input.sword = true;
    input.knockback = 2;
    auto hit = PredictAttack(state, input, "minecraft:player");
    Check(hit.accepted && hit.sweep && !hit.critical && hit.knockback == 2, "stationary sword sweep");

    state.javaWalkDistance = input.speed;
    Check(!PredictAttack(state, input, "minecraft:player").sweep, "walk speed boundary excludes sweep");
    state.javaPreviousWalkDistance = state.javaWalkDistance;
    input.sprinting = true;
    for (const auto* type : {"player", "boat", "chest_boat", "end_crystal", "minecart", "chest_minecart",
                             "furnace_minecart", "command_block_minecart", "tnt_minecart", "hopper_minecart",
                             "spawner_minecart", "fireball", "shulker_bullet"}) {
        hit = PredictAttack(state, input, std::string("minecraft:") + type);
        Check(hit.accepted && !hit.sweep && hit.knockback == 3, "charged sprint adds one knockback level");
    }

    for (const auto* type : {"zombie", "pig", "armor_stand", "item_frame", "painting", "item"}) {
        hit = PredictAttack(state, input, std::string("minecraft:") + type);
        Check(!hit.accepted && !hit.knockback, "no local impulse on rejected or consumed attack");
    }

    input.charged = false;
    hit = PredictAttack(state, input, "minecraft:player");
    Check(hit.knockback == 2 && !hit.sweep && !hit.critical, "weak hit retains enchanted knockback");

    state.onGround = false;
    state.fallDistance = 1;
    input.charged = true;
    Check(!PredictAttack(state, input, "minecraft:player").critical, "sprint prevents critical");
    input.sprinting = false;
    Check(PredictAttack(state, input, "minecraft:player").critical, "falling critical");
    Check(!PredictAttack(state, input, "minecraft:boat").critical, "critical requires living target");
    for (bool* condition : {&input.blind, &input.riding, &state.onClimbable, &state.inWater}) {
        *condition = true;
        Check(!PredictAttack(state, input, "minecraft:player").critical, "critical exclusion");
        *condition = false;
    }

    const Box primary{2, 1, 0, 3, 2, 1};
    Check(WithinSweep(state, primary, {3, 1, 0, 3.5, 2, 1}), "nearby sweep victim");
    Check(!WithinSweep(state, primary, {3.25, 1, 0, 3.75, 2, 1}), "sweep radius strictly below three");
    Check(!WithinSweep(state, primary, {2, 2.25, 0, 2.5, 3, 1}), "vertical sweep limit");
}

static void TestModernTravel() {
    Check(java1201::AttackStrength(4, 4.0, 0.0f) == 0.8f, "attack indicator at tick start");
    Check(java1201::AttackStrength(4, 4.0) == 0.9f, "sprint attack threshold");
    Check(java1201::AttackStrength(5, 4.0) == 1.0f, "full attack strength");
    Check(java1201::AttackStrength(5, 0.0) == 0.0f, "zero attack speed");

    Terrain world;
    world.ground = false;
    auto state = Player(0.5, 80, 0.5);
    state.onGround = false;
    state.vy = 0;

    Controls controls;
    java1201::TravelInput travel;
    travel.glide = true;
    java1201::Tick(state, controls, travel, world);

    Check(state.gliding && state.collisionHeight == 0.6f, "gliding pose");
    Check(std::abs(state.vy + 0.018 * double(0.98f)) < 1e-10, "level glide descent");
    Check(std::abs(state.vz - 0.0018 * double(0.99f)) < 1e-10, "glide lift into forward motion");

    travel.glide = false;
    travel.slowFalling = true;
    state.vy = 0;
    java1201::Tick(state, controls, travel, world);
    Check(!state.gliding && std::abs(state.vy + 0.01 * double(0.98f)) < 1e-10, "slow falling");

    travel.slowFalling = false;
    travel.levitation = 1;
    state.vy = 0;
    java1201::Tick(state, controls, travel, world);
    Check(std::abs(state.vy - 0.01 * double(0.98f)) < 1e-10, "levitation");

    travel.levitation = 0;
    controls.sneak = true;
    java1201::Tick(state, controls, travel, world);
    Check(state.collisionHeight == 1.5f, "modern crouch box");

    Terrain water;
    water.ground = false;
    water.blocks[{0, 3, 0}] = 9 << 4;
    water.blocks[{0, 4, 0}] = 9 << 4;
    state = Player(0.5, 3, 0.5);
    controls.sneak = false;
    controls.sprint = true;
    controls.forward = 1;
    java1201::Tick(state, controls, travel, water);
    Check(state.swimming && state.vz > 0 && state.collisionHeight == 0.6f, "sprint swimming");

    state.y = 3.7;
    state.hasBox = false;
    state.vy = 0;
    java1201::Tick(state, controls, travel, water);
    java1201::Tick(state, controls, travel, water);
    Check(state.swimming && state.inWater, "short swimming box across two water blocks");
}

static double Volume(const Box& box) {
    return std::max(0.0, box.x1 - box.x0) * std::max(0.0, box.y1 - box.y0) * std::max(0.0, box.z1 - box.z0);
}

static bool SameVolume(const std::vector<Box>& observed, const std::vector<Box>& expected) {
    // All coordinates here are exact binary fractions. Java can partition a single
    // solid differently depending on which direction its rod points.
    double difference = 0;
    for (const auto& a : observed) {
        difference += Volume(a);
        for (const auto& b : expected) {
            difference -= 2 * Volume({std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::max(a.z0, b.z0),
                                      std::min(a.x1, b.x1), std::min(a.y1, b.y1), std::min(a.z1, b.z1)});
        }
    }

    for (const auto& b : expected)
        difference += Volume(b);

    return difference == 0;
}

static void TestPistonShapes() {
    struct Sample {
        uint8_t face;
        bool extending;
        bool source;
        uint16_t payload;
        uint8_t tick;
        std::vector<Box> boxes;
    };

    const Sample samples[] = {
#include "../1.20.1/java1201_pistons.inc"
    };

    for (const auto& sample : samples) {
        java1201::MovingBlock block{{0, 0, 0},        sample.payload, sample.face,
                                    sample.extending, sample.source,  sample.tick};
        const auto shape = java1201::PistonCollision(block);
        Check(SameVolume(shape.boxes, sample.boxes), "moving piston collision differs from 1.20.1");
    }
}

static void TestPistonActions() {
    using namespace java1201;

    std::map<PistonCell, uint16_t> cells;
    PistonWorld world{-64, 320, {}, [&](PistonCell cell) {
                          return cells[cell];
                      }};

    const PistonCell base{0, 1, 0};
    cells[base] = 2018;
    for (int i = 1; i <= 12; ++i)
        cells[{i, 1, 0}] = 1;

    const auto full = PlanPiston(world, base, false, 0, 5);
    Check(full.size() == 14 && full.back().motion->source, "twelve blocks and an extending head");
    Check(full.front().position == PistonCell{13, 1, 0} && full.front().motion->state == 1, "last payload");
    cells[{13, 1, 0}] = 1;
    Check(PlanPiston(world, base, false, 0, 5).empty(), "a thirteenth block blocks extension");

    cells = {{base, 2018}, {{1, 1, 0}, 10224}, {{1, 2, 0}, 1}, {{2, 2, 0}, 2354}};
    Check(PlanPiston(world, base, false, 0, 5).empty(), "obsidian blocks a slime side branch");
    cells[{1, 2, 0}] = 19304;
    Check(PlanPiston(world, base, false, 0, 5).size() == 3, "slime does not pull honey");
    cells[{1, 2, 0}] = 1;
    cells[{2, 2, 0}] = 0;
    Check(PlanPiston(world, base, false, 0, 5).size() == 5, "slime pulls an adjacent block");
    cells = {{base, 2018}, {{1, 1, 0}, 2005}};
    Check(!PlanPiston(world, base, false, 0, 5).front().motion, "extension destroys grass");
    cells = {{base, 1993}, {{1, 1, 0}, 2030}, {{2, 1, 0}, 1}};
    const auto retract = PlanPiston(world, base, true, 1, 5);
    Check(retract.size() == 3 && retract[1].position == PistonCell{1, 1, 0} &&
              retract[1].motion->state == 1 && retract[2].motion->state == 1999,
          "sticky piston retracts with a payload");
    Check(PlanPiston(world, base, true, 2, 5).size() == 2, "short pulse releases the payload");
    Check(PlanPiston(world, base, false, 1, 5).empty(), "stale action on wrong piston type");
    world.motion = [](PistonCell position) {
        return MovingBlock{position, 1, 5, true, false, 1};
    };
    cells[{2, 1, 0}] = 2065;
    const auto release = PlanPiston(world, base, true, 1, 5);
    Check(release.front().position == PistonCell{2, 1, 0} && release.front().wire == 1 &&
              !release.front().motion,
          "a rapid reversal finishes the moving payload in place");

    cells = {{base, 2018}, {{1, 1, 0}, 1}};
    world.border = {-5, -5, 2, 5, true};
    Check(PlanPiston(world, base, false, 0, 5).empty(), "a piston cannot push through the border");
    cells = {{{0, 319, 0}, 2021}};
    Check(PlanPiston(world, {0, 319, 0}, false, 0, 1).empty(), "build height limits extension");
}

static void TestPistonPlayer() {
    Terrain world;
    auto player = Player(1 + kHalfWidth);
    std::array<java1201::MovingBlock, 1> blocks{{{{1, 1, 0}, 2029, 5, true, true}}};
    java1201::PushPlayer(player, world, blocks);
    Check(std::abs(player.x - kHalfWidth - 1.51) < 1e-12, "first half step separates the player");
    blocks[0].tick = 1;
    java1201::PushPlayer(player, world, blocks);
    Check(std::abs(player.x - kHalfWidth - 2.01) < 1e-12, "second half step preserves clearance");

    player = Player(1 + kHalfWidth);
    blocks[0] = {{1, 1, 0}, 10224, 5, true, false};
    world.walls = true;
    java1201::PushPlayer(player, world, blocks);
    Check(player.vx == 1 && Body(player).x1 == 2, "slime velocity and wall clipping");

    player = Player(0.5, 1.9375);
    blocks[0].state = 19304;
    java1201::PushPlayer(player, world, blocks);
    Check(player.x == 1, "honey carries a grounded player");
    player = Player(0.5, 1.9375);
    player.onGround = false;
    java1201::PushPlayer(player, world, blocks);
    Check(player.x == 0.5, "honey does not carry an airborne player");
}

int main() {
    TestPistonShapes();
    TestPistonActions();
    TestPistonPlayer();
    TestBoatVectors();
    TestJavaBoat();
    TestModernInputVectors();
    TestModernCorners();
    TestModernEdges();
    TestModernSprint();
    TestModernBlockShapes();
    TestRestoredBlocks();
    TestModernContacts();
    TestModernTrajectory();
    TestModernPoseTransitions();
    TestModernEscape();
    TestModernEnchantedTravel();
    TestModernFlightAndLava();
    TestModernKnockback();
    TestModernAttacks();
    TestModernTravel();

    {
        Terrain world;
        auto modern = Player();
        modern.vx = 0.004;
        auto legacy = modern;
        Controls controls;
        Tick(legacy, controls, world);

        java1201::Tick(modern, controls, {}, world);

        Check(legacy.x == 0.5 && modern.x > 0.5, "version-specific horizontal velocity cutoff");
    }

    {
        State motion = Player();
        motion.jumpDelay = 4;
        ApplyVelocity(motion, {-0.25, 0.5, 0.125}, false);
        Check(motion.vx == -0.25 && motion.vy == 0.5 && motion.vz == 0.125 && motion.onGround &&
                  motion.jumpDelay == 4,
              "S12 replaces all three motion axes without touching contacts");
        ApplyVelocity(motion, {0.125, 0.25, -0.5}, true);
        Check(motion.vx == -0.125 && motion.vy == 0.75 && motion.vz == -0.375,
              "S27 adds explosion motion to preceding S12");
        bool sprint = true;
        int duration = 347;
        ApplyAttackSlowdown(motion, sprint, duration);
        Check(motion.vx == -0.125 * 0.6 && motion.vz == -0.375 * 0.6 && motion.vy == 0.75 && !sprint &&
                  !duration,
              "knockback attack slows only horizontal motion and resets sprint timer");
        ApplyPositionCorrection(motion, 10, 20, 30, 2);
        Check(motion.vx == 0 && motion.vy == 0.75 && motion.vz == 0 && motion.jumpDelay == 4,
              "S08 resets absolute axes but preserves relative velocity");
        PositionLook p{{1234567.1234, 63.0, -1234567.5678}, 43200.0f, 90.0f, 0};
        Check(ValidPositionLook(p), "Java keeps double position and unwrapped yaw");
        p.position[0] = std::numeric_limits<double>::infinity();
        Check(!ValidPositionLook(p), "reject nonfinite Java coordinate");
    }
    Terrain w;
    double remainder = 0;
    Check(AdvanceTickClock(remainder, .25) == 5 && std::abs(remainder) < 1e-10,
          "five ticks after a 250 ms stall");
    Check(AdvanceTickClock(remainder, .475) == 9 && std::abs(remainder - .025) < 1e-10,
          "nine ticks with half a tick retained");
    Check(AdvanceTickClock(remainder, .025) == 1 && std::abs(remainder) < 1e-10,
          "fractional tick carried over");
    Check(AdvanceTickClock(remainder, .825) == 10 && std::abs(remainder - .025) < 1e-10,
          "vanilla ten-tick catch-up cap");
    Check(AdvanceTickClock(remainder, 5) == 10 && std::abs(remainder - .025) < 1e-10,
          "long stalls discard whole excess ticks");
    Check(AdvanceTickClock(remainder, -1) == 0 && std::abs(remainder - .025) < 1e-10,
          "negative elapsed time ignored");
    Check(TrigIndex(std::numeric_limits<float>::infinity()) == 65535 &&
              TrigIndex(-std::numeric_limits<float>::infinity()) == 0,
          "Java saturated float-to-int casts");
    Check(TrigIndex(std::numeric_limits<float>::quiet_NaN()) == 0 && TrigIndex(-1.9f) == 65535,
          "Java NaN conversion and truncation");
    w.blocks[{1, 2, 0}] = 79 * 16;
    Check(WaterFlow(w, 0, 2, 0, 8).y == 0, "ordinary ice does not pull falling water downward");
    w.blocks[{1, 2, 0}] = 16;
    Check(WaterFlow(w, 0, 2, 0, 8).y == -1, "stone wall pulls falling water downward");
    w.blocks.clear();
    w.blocks[{1, 3, 0}] = 65 * 16 + 2;
    Check(WaterFlow(w, 0, 2, 0, 8).y == 0, "ladder collision geometry is not solid material");
    w.blocks[{1, 3, 0}] = 63 * 16;
    Check(WaterFlow(w, 0, 2, 0, 8).y == -1,
          "solid-material sign triggers downward flow even without collision");
    w.blocks.clear();
    w.blocks[{0, 255, 0}] = 16;
    w.blocks[{0, 4095, 0}] = 16;
    State boundedPlayer;
    BorderedWorld bounded(w, {}, boundedPlayer);
    Check(!bounded.Query(0, 255, 0).isAir && bounded.Query(0, -1, 0).isAir && bounded.Query(0, 4095, 0).isAir,
          "Java world height bounds");
    w.blocks.clear();
    auto s = Player(.9);
    w.blocks[{1, 1, 0}] = 16;
    PushOutOfBlocks(s, w);
    Check(s.vx == -double(.1f) && s.vz == 0, "stone overlap pushes west");
    s = Player(.9);
    w.blocks[{1, 1, 0}] = 20 * 16;
    PushOutOfBlocks(s, w);
    Check(s.vx == 0 && s.vz == 0, "glass has a collision box but is not a normal cube");
    s = Player(.9);
    w.blocks[{1, 2, 0}] = 16;
    PushOutOfBlocks(s, w);
    Check(s.vx == -double(.1f), "head obstruction is also tested");
    w.blocks.clear();
    Check(NormalCube(1) && NormalCube(166) && NormalCube(174) && !NormalCube(20) && !NormalCube(46) &&
              !NormalCube(152),
          "normal cube predicates");
    Check(SolidMaterial(63) && SolidMaterial(70) && !SolidMaterial(65) && !SolidMaterial(171),
          "material is independent of collision geometry");

    s = Player();
    s.onGround = false;
    s.y = 10;
    s.vx = s.vy = s.vz = 0;
    Controls c;
    c.forward = 1;
    c.sprint = true;
    Tick(s, c, w);
    Check(std::abs(s.z - (.5 + double(.98f * .02f))) < 1e-12,
          "first sprint air tick uses old jump movement factor");
    const double oldZ = s.z, oldVz = s.vz;
    c.sprint = false;
    Tick(s, c, w);
    Check(std::abs(s.z - (oldZ + oldVz +
                          double(.98f * static_cast<float>(double(.02f) + double(.02f) * .3)))) < 1e-12,
          "first non-sprint air tick uses previous sprint factor");
    Check(s.javaAirSpeed == .02f, "air speed returns to walk factor");

    s = Player(15.5, 10, .5);
    s.onGround = false;
    s.vx = 1;
    s.vy = .2;
    w.limited = true;
    c = {};
    w.blocks[{16, 10, 0}] = 16;
    Tick(s, c, w);
    Check(s.x > 16 && s.vy == -.1 * double(.98f),
          "unloaded destination is not a solid barrier and uses unloaded gravity");
    Check(!w.CollisionColumnPresent(16, 0), "column missing");
    w.limited = false;
    w.blocks.clear();

    s = Player();
    s.vx = .312625;
    s.vy = -.091375;
    s.vz = -.431125;
    s.horizontalCollision = true;
    s.verticalCollision = true;
    s.javaWebPending = true;
    s.fallDistance = 7;
    s.jumpDelay = 8;
    s.hasBox = true;
    ApplyPositionCorrection(s, 12, 8, 7, 1 | 4);
    Check(s.x == 12 && s.y == 8 && s.z == 7 && !s.hasBox, "S08 changes position and reconstructs box");
    Check(s.vx == .312625 && s.vy == 0 && s.vz == -.431125, "S08 resets absolute velocity axes only");
    Check(s.onGround && s.horizontalCollision && s.verticalCollision && s.javaWebPending &&
              s.fallDistance == 7 && s.jumpDelay == 8,
          "S08 preserves movement flags and timers");
    ApplyPositionCorrection(s, 2, 3, 4, 0);
    Check(s.vx == 0 && s.vy == 0 && s.vz == 0, "absolute correction clears motion");
    Check(WireVelocity(1) == 1.0 / 8000 && WireVelocity(65535) == -1.0 / 8000 &&
              WireVelocity(32768) == -32768.0 / 8000,
          "S12 signed velocity decoding");
    Check(WireVelocity(137) != double(float(WireVelocity(137))), "S12 motion is not rounded to float");
    MovementAttribute attr;
    attr.withoutSprint = .1234567890123;
    attr.SetSprinting(true);
    Check(attr.Speed() == float(.1234567890123 * 1.300000011920929),
          "movement modifier before float conversion");
    attr.SetSprinting(false);
    Check(attr.Speed() == float(.1234567890123), "remove sprint modifier");
    attr = {2000, 1};
    Check(attr.Speed() == 1024.f, "vanilla speed attribute limit");

    // Vec3.normalize rounds the length to float before division.
    const auto diagonal = Normalize({1, 0, 1});
    Check(diagonal.x == 1.0 / double(float(std::sqrt(2.0))) && diagonal.z == diagonal.x,
          "Java water current normalization precision");
    w.blocks.clear();
    w.ground = false;
    w.blocks[{1, 1, 0}] = 8 * 16;
    w.blocks[{2, 1, 0}] = 8 * 16 + 3;
    s = Player();
    s.onGround = false;
    s.vx = .45;
    s.vy = 0;
    s.fallDistance = 9;
    Check(!SenseWater(w, s).water, "player starts outside flowing water");
    Move(s, w, s.vx, 0, 0, false, false);
    Check(s.inWater && s.fallDistance == 0 && std::abs(s.vx - (.45 + .014)) < 1e-15,
          "entering water applies current immediately");
    const double enteredVx = s.vx;
    Move(s, w, 0, 0, 0, false, false);
    Check(s.vx == enteredVx, "already-wet player does not receive current twice during one move");
    s = Player();
    s.onGround = false;
    s.vx = .45;
    s.vy = 0;
    s.fallDistance = 9;
    Move(s, w, s.vx, 0, 0, false, false, false);
    Check(s.inWater && s.vx == .45 && s.fallDistance == 0, "flight enters water without current push");
    w.blocks.clear();
    s = Player(.5, 10, .5);
    s.onGround = false;
    s.fallDistance = 1;
    Move(s, w, 0, -(0x1p-24 + 0x1p-50), 0, false, false);
    Check(s.fallDistance == std::nextafter(1.0f, 2.0f),
          "fall distance subtracts double before rounding float");
    w.blocks[{0, 10, 0}] = 65 * 16 + 2;
    s = Player(.5, 10, .5);
    s.onGround = false;
    s.vx = .4;
    s.vy = -.4;
    c = {};
    c.flying = true;
    c.noClip = true;
    Tick(s, c, w);
    Check(!s.onClimbable && std::abs(s.x - .9) < 1e-12 && std::abs(s.y - 9.6) < 1e-12,
          "spectator passes through ladder without climb velocity cap");
    s = Player(.5, 10, .5);
    s.onGround = false;
    s.vx = .4;
    s.vy = -.4;
    c.noClip = false;
    Tick(s, c, w);
    Check(s.onClimbable && std::abs(s.x - (.5 + double(.15f))) < 1e-12 && std::abs(s.y - 9.85) < 1e-12,
          "ordinary flight retains ladder velocity clamp");
    w.blocks.clear();
    State borderPlayer = Player(21.5, 64, -5);
    BorderBounds limits{0, -20, 20, 0, true};
    BorderedWorld borderWorld(w, limits, borderPlayer);
    Check(borderWorld.CollisionQuery(20, 64, -5).Empty() && borderPlayer.javaOutsideBorder,
          "border marks player outside beyond one-block margin");
    borderPlayer.x = 19.5;
    Check(borderWorld.CollisionQuery(20, 64, -5).Empty(), "outside player stays outside near inner edge");
    borderPlayer.x = 18.5;
    Check(!borderWorld.CollisionQuery(20, 64, -5).Empty() && !borderPlayer.javaOutsideBorder,
          "border collision restored after inward margin");
    borderPlayer.x = 20.5;
    Check(!borderWorld.CollisionQuery(20, 64, -5).Empty() && !borderPlayer.javaOutsideBorder,
          "inside player remains inside near outer edge");
    ApplyPositionCorrection(borderPlayer, 21.5, 64, -5, 0);
    Check(!borderPlayer.javaOutsideBorder,
          "position correction preserves border hysteresis until collision query");
    Check(borderWorld.CollisionQuery(20, 64, -5).Empty() && borderPlayer.javaOutsideBorder,
          "border state updates at next collision query");
    w.ground = true;

    // Repeatedly jump into walls and the inside corner with sprint held. Use
    // exact AABB faces and assert wall-axis motion, collision, and sprint state.
    w.walls = true;
    int contacts = 0, landings = 0, jumps = 0, stops = 0;
    s = Player();
    bool sprint = false;
    int duration = 0, tap = 0;
    for (int i = 0; i < 240; ++i) {
        const bool wall = s.horizontalCollision, wasGround = s.onGround;
        UpdateSprint(sprint, duration, tap, false, i != 0, 1, s.onGround, wall, true, true, false, false);
        if (wall) {
            Check(!sprint, "wall collision cancels sprint on next tick");
            ++stops;
        }
        c = {};
        c.forward = 1;
        c.jump = true;
        c.sprint = sprint;
        c.speed = sprint ? float(double(.1f) * 1.300000011920929) : .1f;
        s.yaw = i < 80 ? -45.f : i < 160 ? 0.f : -90.f;
        if (Tick(s, c, w))
            ++jumps;
        if (!wasGround && s.onGround)
            ++landings;
        auto b = Body(s);
        Check(b.x1 <= 2 && b.z1 <= 5 && b.y0 >= 1, "no wall, corner or floor penetration");
        if (s.horizontalCollisionX) {
            Check(s.vx == 0, "wall clips X motion");
            ++contacts;
        }
        if (s.horizontalCollisionZ) {
            Check(s.vz == 0, "wall clips Z motion");
            ++contacts;
        }
    }
    Check(contacts > 100 && stops > 50 && jumps > 10 && landings > 10,
          "repeated sprint-jump wall scenario exercised");
    // No artificial living entity or minecart push. Boat remains collidable.
    for (auto type : {"minecraft:player", "minecraft:zombie", "minecraft:armor_stand", "minecraft:minecart"})
        Check(!SolidEntityBox(type, 1, 1, 1), "ordinary entities have no client solid box");
    Check(SolidEntityBox("minecraft:boat", 1, 1, 1).has_value(), "boats keep their solid box");
    std::cout << checks << " Java movement regression checks passed; " << contacts << " wall contacts, "
              << jumps << " jumps, " << landings << " landings\n";
}
