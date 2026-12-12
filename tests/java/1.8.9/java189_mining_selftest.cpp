#include "world/movement/java/1.8.9/Mining.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
using namespace perlin::physics::java189;
static int checks;
static void Check(bool good, const char* what) {
    ++checks;
    if (!good) {
        std::cerr << what << '\n';
        std::exit(1);
    }
}
static bool Near(float a, float b) {
    return std::abs(a - b) < 0.000001f;
}
static uint16_t Raw(int id, int meta = 0) {
    return static_cast<uint16_t>(id * 16 + meta);
}
static float Progress(int id, MiningConditions c, int meta = 0) {
    return MiningProgress(Raw(id, meta), MiningProfile(Raw(id, meta), {99, MiningTool::None, 0}), c);
}
int main() {
    MiningConditions c;
    Check(Near(Progress(1, c), 1.f / 150), "hand cannot harvest stone");
    c.item = "minecraft:wooden_pickaxe";
    Check(Near(Progress(1, c), 2.f / 45), "wood pickaxe stone");
    Check(Near(Progress(56, c), 2.f / 300), "wood pickaxe diamond ore cannot harvest");
    c.item = "minecraft:diamond_pickaxe";
    Check(Near(Progress(56, c), 8.f / 90), "diamond pickaxe ore");
    Check(Near(Progress(49, c), 8.f / 1500), "obsidian harvest");
    c.item = "minecraft:golden_pickaxe";
    Check(Near(Progress(49, c), 12.f / 5000), "gold cannot harvest obsidian");
    c.item = "minecraft:iron_pickaxe";
    c.efficiency = 3;
    Check(Near(Progress(1, c), 16.f / 45), "efficiency III");
    c.haste = 2;
    Check(Near(Progress(1, c), 16.f * 1.4f / 45), "haste II");
    c.fatigue = 3;
    Check(Near(Progress(1, c), 16.f * 1.4f * .0027f / 45), "fatigue III");
    c.fatigue = 4;
    Check(Near(Progress(1, c), 16.f * 1.4f * .00081f / 45), "fatigue IV");
    c = {"minecraft:iron_pickaxe"};
    c.onGround = false;
    c.headInWater = true;
    Check(Near(Progress(1, c), 6.f / (45 * 25)), "airborne underwater slowdown");
    c.aquaAffinity = true;
    Check(Near(Progress(1, c), 6.f / (45 * 5)), "aqua affinity");
    c = {"minecraft:shears"};
    Check(Near(Progress(35, c), 5.f / (.8f * 30)), "shears wool");
    Check(Near(Progress(18, c), 15.f / (.2f * 30)), "shears leaves");
    Check(Near(Progress(30, c), 15.f / (4 * 30)), "shears cobweb");
    c = {"minecraft:iron_sword"};
    Check(Near(Progress(30, c), 15.f / (4 * 30)), "sword web");
    Check(Near(Progress(1, c), 1.f / 150), "sword not stone tool");
    c = {"minecraft:diamond_shovel"};
    Check(Near(Progress(78, c), 8.f / 3), "shovel snow instant");
    c = {};
    Check(Progress(7, c) == 0 && Progress(166, c) == 0, "unbreakable blocks");
    Check(Progress(37, c) == 1 && Progress(46, c) == 1, "instant flowers and TNT");
    Check(Near(Progress(44, c, 8), Progress(44, c, 0)), "slab metadata preserves hardness");
    Check(EyeInWater(Raw(8), .999) && !EyeInWater(Raw(8, 7), .5) && EyeInWater(Raw(9, 8), .999),
          "water level at eye");
    Check(!EyeInWater(Raw(10), .2), "lava not water");
    Check(BlockReach(false) == 4.5 && BlockReach(true) == 5 && EntityReach(false) == 3 &&
              EntityReach(true) == 6,
          "vanilla interaction distances");
    std::cout << checks << " Java 1.8.9 mining and interaction checks passed\n";
}
