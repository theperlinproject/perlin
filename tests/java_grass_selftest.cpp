#include "client/systems/blocks/JavaGrass.hpp"
#include "client/systems/resources/PackRoots.hpp"
#include <iostream>
using namespace perlin;
int main() {
    int failed = 0;
    const auto check = [&](bool ok, const char* name) {
        if (!ok) {
            std::cerr << name << '\n';
            ++failed;
        }
    };
    const auto color = [&](std::string_view name) {
        const auto* b = JavaFoliageBiome(name);
        return b ? JavaGrassRgb(*b) : 0u;
    };
    check(color("minecraft:plains") == 0x91bd59, "plains");
    check(color("minecraft:forest") == 0x79c05a, "forest");
    check(color("minecraft:roofed_forest") == 0x507a32, "dark forest alias");
    check(color("minecraft:ice_plains") == 0x80b497, "snowy plains alias");
    check(color("minecraft:pale_garden") == 0x778272, "pale garden");
    check(color("minecraft:cherry_grove") == 0xb6db61, "cherry grove");
    check(color("minecraft:mesa") == 0x90814d, "badlands alias");
    check(color("minecraft:taiga") == 0x86b783, "taiga");
    check(color("fixture:plains") == 0, "custom namespace is not vanilla");
    check(JavaGrassPlant("minecraft:bush") && JavaGrassPlant("minecraft:fern") &&
              JavaGrassPlant("minecraft:short_grass"),
          "grass plants");
    check(!JavaGrassPlant("minecraft:dead_bush") && !JavaGrassPlant("minecraft:firefly_bush") &&
              !JavaGrassPlant("custom:bush"),
          "untinted plants");
    check(JavaDarkForestGrass(0x79c05a) == 0x507a32, "dark forest modifier");
    check(JavaSwampGrassRgb(0, 0) == 0x6a7039, "swamp origin");
    bool dark = false, light = false;
    for (int x = -300; x < 300; x += 11)
        for (int z = -300; z < 300; z += 7) {
            auto c = JavaSwampGrassRgb(x, z);
            dark |= c == 0x4c763c;
            light |= c == 0x6a7039;
        }
    check(dark && light, "swamp spatial colors");
    auto roots = packroots::Discover({"Nested/manifest.json", "Nested/biomes/swamp.client_biome.json"});
    check(roots.size() == 1 && roots[0].prefix == "Nested/" && !roots[0].java, "biome only pack");
    roots = packroots::Discover({"biomes_client.json"});
    check(roots.size() == 1 && roots[0].prefix.empty(), "legacy biome pack");
    return failed ? 1 : 0;
}
