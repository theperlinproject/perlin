#include "network/java/JavaLegacyText.hpp"
#include "world/movement/java/1.8.9/Collision.hpp"
#include "network/java/JavaMovement.hpp"
#include "network/java/JavaChunks.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include <iostream>
#include <cstdlib>
using namespace perlin;
static void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << message << '\n';
        std::abort();
    }
}
struct CarpetWorld : physics::World {
    static uint16_t Raw(int x, int y, int z) {
        if (y == 0)
            return 16;
        if (y == 1 && x == 1 && z == 0)
            return 171 * 16 + 14;
        return 0;
    }
    physics::BlockShape Query(int x, int y, int z) const override {
        return physics::java189::LegacyCollision(Raw(x, y, z), x, y, z, Raw);
    }
};
struct FixtureWorld : physics::World {
    int kind = 0;
    std::vector<physics::Box> entities;
    const std::vector<physics::Box>* CollisionEntityBoxes() const override {
        return &entities;
    }
    physics::BlockShape Query(int x, int y, int z) const override {
        physics::BlockShape b;
        if (y == 0 && (kind != 3 || x == 0 && z == 0)) {
            b.boxes.push_back({0, 0, 0, 1, 1, 1});
            b.isAir = false;
        }
        if (kind == 1 && x == 1 && y == 1) {
            b.boxes.push_back({0, 0, 0, 1, 1, 1});
            b.isAir = false;
        }
        if (kind == 2 && x == 1 && y == 1) {
            b.boxes.push_back({0, 0, 0, 1, .5, 1});
            b.isAir = false;
        }
        if (kind == 4 && y == 1) {
            b.fluid = 1;
            b.fluidDepth = 0;
        }
        if (kind == 5 && y == 0)
            b.surface = 1;
        if (kind == 6 && y == 1)
            b.climbable = true;
        return b;
    }
};
int main() {
    using namespace java;
    PositionLook old{{20000000.125, 64, 4.5}, 170, 15, 0}, next;
    Writer tele;
    tele.F64(.03125);
    tele.F64(80);
    tele.F64(-1.25);
    tele.F32(30);
    tele.F32(-20);
    tele.U8(1 | 4 | 8 | 16);
    Reader r{tele.bytes};
    Check(ReadPositionLook(r, old, next) && next.position[0] == 20000000.15625 && next.position[1] == 80 &&
              next.position[2] == 3.25 && next.yaw == 200 && next.pitch == -5,
          "relative teleport precision");
    MovementEncoder enc;
    Writer p;
    Check(enc.Encode(next, false, p) == 6 && p.bytes.size() == 33, "full position look");
    p = {};
    Check(enc.Encode(next, true, p) == 3 && p.bytes.size() == 1, "ground only");
    next.yaw = 180;
    p = {};
    Check(enc.Encode(next, true, p) == 5 && p.bytes.size() == 9, "look only");
    next.position[0] += .03125;
    p = {};
    Check(enc.Encode(next, true, p) == 4 && p.bytes.size() == 25, "position only");
    for (int i = 0; i < 20; i++) {
        p = {};
        Check(enc.Encode(next, true, p) == 3, "stationary tick");
    }
    p = {};
    Check(enc.Encode(next, true, p) == 4, "position heartbeat after 20 stationary ticks");
    const auto j = JavaCell(3, 7, 12), q = PerlinCell(3, 7, 12);
    Check(j != q, "coordinate fixture");
    Bytes col(ColumnBytes(5, true, true));
    col[j * 2] = 0x31;
    col[j * 2 + 1] = 1;
    col[8192 * 2 + j / 2] = 0xa5;
    col[8192 * 2 + 2048 * 2 + j / 2] = 0xc7;
    col[col.size() - 256 + 12 * 16 + 3] = 42;
    Reader chunk{col};
    bool section = false, light = false, biome = false;
    Check(DecodeColumn(
              chunk, 5, true, true,
              [&](int y, const auto& raw) {
                  if (y == 0) {
                      std::array<uint16_t, 4096> map{};
                      ReorderSection(raw, map, [](auto x) {
                          return x;
                      });
                      section = map[q] == 0x131;
                  }
              },
              [&](auto raw) {
                  biome = ExpandBiomes(raw)[q] == 42;
              },
              [&](int y, const auto& data) {
                  if (y == 0)
                      light = data[j] == ((j & 1) ? 0xca : 0x75);
              }),
          "chunk decode");
    Check(section && light && biome, "asymmetric coordinates and packed lighting");
    Writer meta;
    meta.U8(0);
    meta.U8(0x28);
    meta.U8(0x61);
    meta.F32(12.5f);
    meta.U8(0x82);
    meta.String("Test");
    meta.U8(0xaa);
    meta.U16(276);
    meta.U8(1);
    meta.U16(5);
    meta.U8(0);
    meta.U8(127);
    Reader mr{meta.bytes};
    std::vector<Metadata> m;
    Check(ReadMetadata(mr, m) && m.size() == 4 && m[0].integer == 40 && m[1].real == 12.5 &&
              m[2].text == "Test" && m[3].item.id == 276,
          "metadata decode");
    meta.bytes.pop_back();
    Reader bad{meta.bytes};
    Check(!ReadMetadata(bad, m), "metadata terminator");
    Check(std::abs(AttributeValue(.1, {.02, .5, 0}, 1.3) - .234) < 1e-10, "attribute operation order");
    Check(LegacyBlock(44 * 16 + 5) == "minecraft:stone_brick_slab" &&
              LegacyProperties(53 * 16 + 6)[1].second == "1",
          "legacy state");
    using namespace physics;
    using namespace physics::java189;
    FixtureWorld w;
    State s;
    s.x = s.z = .5;
    s.y = 1;
    s.onGround = true;
    s.vy = -.0784;
    Controls c;
    c.forward = 1;
    for (int i = 0; i < 10; i++)
        Tick(s, c, w);
    Check(s.z > 1.5 && s.onGround && std::abs(s.y - 1) < 1e-9, "walk on ground");
    c.jump = true;
    c.sprint = true;
    double before = s.y;
    Tick(s, c, w);
    Check(s.y > before + .4 && s.vy > 0, "sprint jump");
    c.jump = false;
    for (int i = 0; i < 30; i++)
        Tick(s, c, w);
    Check(s.onGround && std::abs(s.y - 1) < 1e-9, "landing");
    w.kind = 1;
    s = {};
    s.x = s.z = .5;
    s.y = 1;
    s.onGround = true;
    s.vx = .7;
    s.vy = -.08;
    Move(s, w, s.vx, s.vy, 0, false, false);
    Check(s.x <= .700001 && s.horizontalCollision, "wall clipping");
    w.kind = 2;
    s = {};
    s.x = s.z = .5;
    s.y = 1;
    s.onGround = true;
    s.vx = .7;
    s.vy = -.08;
    Move(s, w, s.vx, s.vy, 0, false, false);
    Check(s.x > 1 && std::abs(s.y - 1.5) < 1e-8, "half slab step");
    w.kind = 3;
    s = {};
    s.x = s.z = .5;
    s.y = 1;
    s.onGround = true;
    s.vx = 1;
    s.vy = -.08;
    Move(s, w, s.vx, s.vy, 0, true, false);
    Check(s.x < 1.31, "sneak ledge");
    w.kind = 4;
    s = {};
    s.x = s.z = .5;
    s.y = 1;
    s.vy = 0;
    c = {};
    c.jump = true;
    Tick(s, c, w);
    Check(s.inWater && s.y > 1, "water jump");
    w.kind = 5;
    s = {};
    s.x = s.z = .5;
    s.y = 1.1;
    s.vy = -.4;
    Move(s, w, 0, s.vy, 0, false, false);
    Check(s.vy > 0 && s.onGround, "slime rebound");
    w.kind = 6;
    s = {};
    s.x = s.z = .5;
    s.y = 1.5;
    s.vy = -.5;
    c = {};
    c.sneak = true;
    Tick(s, c, w);
    Check(s.onClimbable && s.y >= 1.49, "ladder sneak hold");
    const std::string styled = "\xc2\xa7"
                               "lBED \xc2\xa7"
                               "eWARS";
    const std::string normal = "\xc2\xa7"
                               "lBED \xc2\xa7"
                               "r\xc2\xa7"
                               "eWARS";
    Check(LegacyDisplayText(styled) == normal && LegacyDisplayText(normal) == normal,
          "Java color resets active styles, idempotent");
    Check(LegacyDisplayText("\xc2\xa7"
                            "e\xc2\xa7"
                            "lBED WARS") == "\xc2\xa7"
                                            "e\xc2\xa7"
                                            "lBED WARS",
          "Java color followed by explicit bold stays active");
    CarpetWorld carpet;
    for (int i = 0; i < 100; ++i) {
        s = {};
        s.x = s.z = .5;
        s.y = 1;
        s.onGround = true;
        s.vy = -.0784;
        Move(s, carpet, .7, s.vy, 0, false, false);
        Check(s.hasBox && s.onGround && !s.horizontalCollision && std::abs(s.y - 1.0625) < 1e-10,
              "carpet step and ground state");
        const auto box = s.box;
        Move(s, carpet, .4, -.0784, 0, false, false);
        Check(s.onGround && s.box.x0 == box.x0 + .4 && std::abs(s.y - 1.0625) < 1e-10,
              "persistent exact box while crossing carpet");
        Move(s, carpet, .8, -.0784, 0, false, false);
        Move(s, carpet, .2, -.0784, 0, false, false);
        Check(s.onGround && std::abs(s.y - 1) < 1e-10 && !s.horizontalCollision,
              "carpet exit returns to ground");
    }
    // Living entity contact is not locally solid and must not invent momentum.
    FixtureWorld empty, occupied;
    for (const char* type :
         {"minecraft:player", "minecraft:zombie", "minecraft:armor_stand", "minecraft:minecart"}) {
        if (auto b = SolidEntityBox(type, .5, 1, 1.5))
            occupied.entities.push_back(*b);
    }
    for (int pass = 0; pass < 100; ++pass) {
        State reference{}, contact{};
        reference.x = contact.x = .5;
        reference.z = contact.z = .5;
        reference.y = contact.y = 1;
        reference.onGround = contact.onGround = true;
        reference.vy = contact.vy = -.0784;
        Controls walk;
        walk.forward = 1;
        for (int i = 0; i < 20; ++i) {
            Tick(reference, walk, empty);
            Tick(contact, walk, occupied);
            Check(reference.x == contact.x && reference.y == contact.y && reference.z == contact.z &&
                      reference.vx == contact.vx && reference.vz == contact.vz,
                  "no artificial Java mob push");
        }
    }
    // A boat has a real collision box and cannot be passed through horizontally
    // when its top is above the player's step height.
    occupied.entities.push_back(*SolidEntityBox("minecraft:boat", 1.75, 1.125, .5));
    s = {};
    s.x = s.z = .5;
    s.y = 1;
    s.onGround = true;
    s.vx = .7;
    s.vy = -.0784;
    Move(s, occupied, s.vx, s.vy, 0, false, false);
    Check(s.horizontalCollision && s.vx == 0 && std::abs(s.x - (1 - kHalfWidth)) < 1e-9,
          "boat wall collision");
    s = {};
    s.x = 1.75;
    s.z = .5;
    s.y = 2;
    s.vy = -.5;
    Move(s, occupied, 0, s.vy, 0, false, false);
    Check(s.onGround && std::abs(s.y - (1.125 + double(.6f))) < 1e-9, "land on boat");
    s = {};
    s.x = s.z = .5;
    s.y = 1;
    s.vx = 1;
    Move(s, occupied, 1, 0, 0, false, true);
    Check(std::abs(s.x - 1.5) < 1e-9 && !s.horizontalCollision, "spectator ignores boats");
    std::cout
        << "Java 1.8.9 teleport, movement packets, chunk coordinates and light, metadata, attributes, legacy states and physics fixtures passed\n";
}
