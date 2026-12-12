#include "world/movement/java/1.12.2/Boat.hpp"
#include "world/movement/java/1.12.2/Collision.hpp"
#include "network/java/1.12.2/Java1122Wire.hpp"

#include <cstdlib>
#include <iostream>
#include <map>

using namespace perlin::physics;
namespace v = perlin::physics::java1122;
namespace j = perlin::java;
namespace wire = perlin::java::v1122;
static unsigned checks = 0;
static void Check(bool value, const char* what) {
    ++checks;
    if (!value) {
        std::cerr << "FAIL: " << what << '\n';
        std::exit(1);
    }
}
struct Terrain final : World {
    std::map<std::array<int, 3>, uint16_t> blocks;
    uint16_t Raw(int x, int y, int z) const {
        auto it = blocks.find({x, y, z});
        return it == blocks.end() ? 0 : it->second;
    }
    BlockShape Query(int x, int y, int z) const override {
        return v::Collision(Raw(x, y, z), x, y, z, [&](int a, int b, int c) {
            return Raw(a, b, c);
        });
    }
};
int main() {
    for (unsigned keys = 0; keys < 16; ++keys) {
        v::BoatControls c{bool(keys & 1), bool(keys & 2), bool(keys & 4), bool(keys & 8)};
        const auto paddle = c.Paddles();
        Check(paddle[0] == (c.forward || (c.right && !c.left)), "left paddle truth table");
        Check(paddle[1] == (c.forward || (c.left && !c.right)), "right paddle truth table");
        auto packet = wire::BoatPaddles(paddle[0], paddle[1]);
        Check(wire::ValidateServerbound(uint32_t(packet.id), packet.body.bytes), "valid paddles packet");
    }
    v::BoatState boat;
    boat.y = 100;
    v::AccelerateBoat(boat, {false, false, true, false}, {});
    Check(boat.vz == double(.04f) && boat.vy == -double(.04f), "first forward tick");
    v::AccelerateBoat(boat, {false, false, true, false}, {});
    Check(boat.vz == double(.04f) * double(.9f) + double(.04f), "drag precedes rowing");
    v::BoatState turn;
    v::AccelerateBoat(turn, {true, false, false, false}, {});
    Check(turn.yaw == -1 && turn.turn == -1 && turn.vx > 0 && turn.vz > 0, "left turn acceleration");
    v::BoatState back;
    v::AccelerateBoat(back, {false, false, false, true}, {});
    Check(back.vz == -double(.005f), "reverse acceleration");
    v::BoatState submerged;
    submerged.medium = v::BoatMedium::Submerged;
    submerged.vz = 1;
    v::AccelerateBoat(submerged, {}, {v::BoatMedium::Submerged, 1, 0});
    Check(submerged.vz == double(.45f), "submerged drag");
    Check(std::abs(submerged.vy - (-double(.04f) + double(.01f) * .06153846016296973) * .75) < 1e-12,
          "submerged buoyancy");
    v::BoatState flowing;
    flowing.medium = v::BoatMedium::FlowingWater;
    v::AccelerateBoat(flowing, {}, {v::BoatMedium::FlowingWater, 1, 0});
    Check(flowing.vy == -.0007, "flowing water gravity");
    Terrain world;
    boat = {};
    boat.x = boat.z = .5;
    boat.y = 1;
    for (int x = -2; x <= 2; ++x)
        for (int z = -2; z <= 2; ++z)
            world.blocks[{x, 0, z}] = 79 << 4;
    auto land = v::SenseBoat(boat, world);
    Check(land.medium == v::BoatMedium::Land && std::abs(land.slipperiness - .98f) < 1e-6f, "ice friction");
    boat.vz = .2;
    v::TickBoat(boat, {}, world);
    Check(boat.onGround && boat.y == 1 && boat.vy == 0, "land collision and gravity");
    world.blocks[{0, 1, 1}] = 1 << 4;
    boat.x = .5;
    boat.z = -.2;
    boat.vz = 1;
    v::TickBoat(boat, {}, world);
    Check(boat.Bounds().z1 <= 1 && boat.vz == 0, "boat cannot step through wall");
    world.blocks.clear();
    boat = {};
    boat.x = boat.z = .5;
    boat.y = .5;
    world.blocks[{0, 0, 0}] = 9 << 4;
    auto water = v::SenseBoat(boat, world);
    Check(water.medium == v::BoatMedium::Water && water.surface > boat.y, "surface water contact");
    boat.y = .1;
    Check(v::SenseBoat(boat, world).medium == v::BoatMedium::Submerged, "under source water");
    world.blocks[{0, 0, 0}] = (9 << 4) | 1;
    Check(v::SenseBoat(boat, world).medium == v::BoatMedium::FlowingWater, "under flowing water");
    world.blocks[{0, 1, 0}] = 9 << 4;
    Check(v::BoatWaterHeight(world, 0, 0, 0, world.Query(0, 0, 0)) != 1.f,
          "nonzero water level remains partial");
    world.blocks[{0, 0, 0}] = 9 << 4;
    Check(v::BoatWaterHeight(world, 0, 0, 0, world.Query(0, 0, 0)) == 1.f,
          "stacked source water full height");
    boat.y = .8;
    boat.medium = v::BoatMedium::Air;
    boat.lastVerticalVelocity = -1.2;
    const double entry = v::BoatWaterLevelAbove(boat, world);
    v::TickBoat(boat, {}, world);
    Check(boat.y == entry - v::BoatState::height + .101 && boat.medium == v::BoatMedium::Water,
          "water entry scans surface and resets vertical velocity");
    world.blocks.clear();
    world.blocks[{0, 0, 0}] = 111 << 4;
    const Box pad{0, 0, 0, 1, 1, 1};
    Check(java189::Collision(world, pad).size() == 1, "players collide with lily pads");
    Check(java189::Collision(world, pad, true).empty(), "boat ignores lily pad collision");
    Check(world.Query(0, 0, 0).boxes[0].y1 == .09375, "1.12 lily pad thickness");
    boat = {};
    boat.x = 10;
    boat.y = 64;
    boat.z = 20;
    const auto first = v::BoatSeat(boat, 0, 2), second = v::BoatSeat(boat, 1, 2);
    Check(first[2] > 20 && second[2] < 20, "two rider positions separated");
    Check(first[1] == 64 + double(float(-.1 - .35)), "player mounted vertical offset");
    auto p = wire::VehiclePosition({{12.125, 64.03125, -8.75}, 321.5f, -10.25f});
    Check(p.id == wire::Serverbound::VehicleMove && p.body.bytes.size() == 32, "vehicle packet layout");
    Check(wire::ValidateServerbound(uint32_t(p.id), p.body.bytes), "vehicle packet validates");
    j::Reader r{p.body.bytes};
    Check(r.F64() == 12.125 && r.F64() == 64.03125 && r.F64() == -8.75, "double coordinates preserved");
    Check(r.F32() == 321.5f && r.F32() == -10.25f && r.Remaining() == 0, "vehicle rotation exact");
    for (size_t n = 0; n < p.body.bytes.size(); ++n)
        Check(!wire::ValidateServerbound(uint32_t(p.id), std::span(p.body.bytes).first(n)),
              "reject truncated vehicle packet");
    std::cout << "java1122_boat_selftest: " << checks << " checks passed\n";
}
