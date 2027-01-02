#include "client/systems/resources/BetaTextures.hpp"
#include <gtest/gtest.h>

TEST(BetaTextures, AtlasAndAnimation) {
    using namespace perlin;
    Texture terrain, items, result;
    for (const auto& sheet : betaart::sheets) {
        Texture decoded;
        ASSERT_TRUE(LoadTextureMemory(sheet.bytes.data(), sheet.bytes.size(), decoded));
        ASSERT_TRUE(decoded.pixels.size() == size_t(decoded.width * decoded.height * 4));
    }
    const auto check = [&](const char* path, const Texture& atlas, int tile) {
        ASSERT_TRUE(betaart::Load(path, terrain, items, result));
        ASSERT_TRUE(result.width == 16 && result.height == 16);
        for (int y = 0; y < 16; ++y) {
            const int start = ((tile / 16 * 16 + y) * 256 + tile % 16 * 16) * 4;
            ASSERT_TRUE(std::equal(atlas.pixels.begin() + start, atlas.pixels.begin() + start + 64,
                                   result.pixels.begin() + y * 64));
        }
    };
    check("textures/blocks/grass_top.png", terrain, 0);
    check("textures/blocks/grass_side_overlay.png", terrain, 38);
    check("textures/blocks/leaves_oak.tga", terrain, 52);
    check("textures/items/diamond_sword.png", items, 67);
    check("textures/items/iron_pickaxe.png", items, 98);
    check("textures/block/orange_wool.png", terrain, 210);
    check("textures/blocks/wool_colored_black.png", terrain, 113);
    check("textures/blocks/wool_colored_silver.png", terrain, 225);
    check("textures/blocks/wheat_stage_7.png", terrain, 95);
    ASSERT_TRUE(!betaart::Load("textures/blocks/unknown.png", terrain, items, result));
    ASSERT_TRUE(betaart::Load("textures/environment/moon_phases.png", terrain, items, result));
    ASSERT_TRUE(result.width == result.height * 2);
    ASSERT_TRUE(std::equal(result.pixels.begin(), result.pixels.begin() + result.pixels.size() / 2,
                           result.pixels.begin() + result.pixels.size() / 2));
}
