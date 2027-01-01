#include "SelfTestGlobals.hpp"
#include "client/systems/blocks/BeaconShape.hpp"
#include "world/level/Level.hpp"

#include <gtest/gtest.h>

using namespace perlin;

namespace {
    constexpr int kX = 8, kY = 70, kZ = 8;

    struct Hill {
        Level level;

        Hill() {
            level.EnsureChunk(0, 0);
            test::G().lightRegistry.ReplaceCustom({}, {{"minecraft:stone", 15}, {"minecraft:glass", 0}});
        }
        ~Hill() {
            test::G().lightRegistry.ReplaceCustom({}, {});
        }
        void Put(int y, const char* name) {
            level.SetBlock(kX, y, kZ, test::G().blockRegistry.Intern(name, {}));
        }
        void Layer(int depth, const char* name) {
            const uint16_t block = test::G().blockRegistry.Intern(name, {});
            for (int dx = -depth; dx <= depth; ++dx)
                for (int dz = -depth; dz <= depth; ++dz)
                    level.SetBlock(kX + dx, kY - depth, kZ + dz, block);
        }
        BeaconShape Look() const {
            return ShapeOfBeacon(level, kX, kY, kZ);
        }
    };
}

TEST(BeaconShape, CountsWholeLayersOfMetalAndGems) {
    Hill hill;
    EXPECT_EQ(hill.Look().layers, 0);
    EXPECT_TRUE(hill.Look().beam.empty());
    hill.Layer(1, "minecraft:iron_block");
    hill.Layer(3, "minecraft:gold_block");
    EXPECT_EQ(hill.Look().layers, 1) << "the second layer is missing";
    hill.Layer(2, "minecraft:emerald_block");
    hill.Layer(4, "minecraft:netherite_block");
    EXPECT_EQ(hill.Look().layers, 4);
    hill.level.SetBlock(kX + 2, kY - 2, kZ - 2, test::G().blockRegistry.Intern("minecraft:dirt", {}));
    EXPECT_EQ(hill.Look().layers, 1);
}

TEST(BeaconShape, GlassColoursTheLightAboveIt) {
    Hill hill;
    hill.Layer(1, "minecraft:diamond_block");
    hill.Put(kY + 3, "minecraft:red_stained_glass");
    hill.Put(kY + 5, "minecraft:blue_stained_glass_pane");
    hill.Put(kY + 6, "minecraft:glass");
    const auto beam = hill.Look().beam;
    ASSERT_EQ(beam.size(), 3u);
    EXPECT_EQ(beam[0].height, 3);
    EXPECT_EQ(beam[0].color, (std::array{1.0f, 1.0f, 1.0f}));
    EXPECT_EQ(beam[1].height, 2);
    EXPECT_FLOAT_EQ(beam[1].color[0], 0xB0 / 255.0f);
    EXPECT_FLOAT_EQ(beam[1].color[2], 0x26 / 255.0f);
    EXPECT_GT(beam[2].height, 1000);
    EXPECT_NEAR(beam[2].color[0], (0xB0 + 0x3C) / 510.0f, 1e-5f);
}

TEST(BeaconShape, StoneShutsOutTheLightAndBedrockDoesNot) {
    Hill hill;
    hill.Layer(1, "minecraft:diamond_block");
    hill.Put(kY + 9, "minecraft:stone");
    EXPECT_EQ(hill.Look().layers, 1);
    EXPECT_TRUE(hill.Look().beam.empty());
    hill.Put(kY + 9, "minecraft:bedrock");
    EXPECT_EQ(hill.Look().beam.size(), 1u);
}
