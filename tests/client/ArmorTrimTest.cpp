#include "client/systems/hud/HudState.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "client/systems/sprites/TrimTexture.hpp"
#include "util/Nbt.hpp"
#include "world/item/ArmorTrim.hpp"

#include <gtest/gtest.h>
#include <array>
#include <map>
#include <string>

namespace {
    using namespace perlin;
    using Pixel = std::array<unsigned char, 4>;

    Texture Image(int width, std::initializer_list<Pixel> pixels) {
        Texture out;
        out.width = width;
        out.height = static_cast<int>(pixels.size()) / width;
        for (const auto& pixel : pixels)
            out.pixels.insert(out.pixels.end(), pixel.begin(), pixel.end());
        return out;
    }
    Pixel At(const Texture& image, int x, int y = 0) {
        const auto* from = &image.pixels[static_cast<size_t>(y * image.width + x) * 4];
        return {from[0], from[1], from[2], from[3]};
    }

    constexpr Pixel kIron{200, 200, 200, 255}, kClear{0, 0, 0, 0};
    constexpr Pixel kLight{224, 224, 224, 255}, kDark{32, 32, 32, 255};
    constexpr Pixel kLightColor{203, 255, 245, 255}, kDarkColor{4, 81, 95, 255};

    ui::FindTexture Pictures(std::map<std::string, Texture> pictures) {
        pictures["textures/trims/color_palettes/trim_palette"] = Image(2, {kLight, kDark});
        pictures["textures/trims/color_palettes/diamond"] = Image(2, {kLightColor, kDarkColor});
        return [pictures = std::move(pictures)](const std::string& path, Texture& out) {
            const auto found = pictures.find(path);
            if (found == pictures.end())
                return false;
            out = found->second;
            return true;
        };
    }

    TEST(ArmorTrim, NamesComeFromTheItems) {
        EXPECT_EQ(TrimPatternOf("minecraft:coast_armor_trim_smithing_template"), "coast");
        EXPECT_EQ(TrimPatternOf("minecraft:netherite_upgrade_smithing_template"), "");
        EXPECT_EQ(TrimMaterialOf("minecraft:lapis_lazuli"), "lapis");
        EXPECT_EQ(TrimMaterialOf("minecraft:resin_brick"), "resin");
        EXPECT_EQ(TrimMaterialOf("minecraft:dirt"), "");
    }

    TEST(ArmorTrim, ArmourOfTheSameMaterialUsesDarkerColours) {
        for (const auto* material : {"iron", "diamond", "netherite", "copper"})
            EXPECT_EQ(TrimPalette("minecraft:" + std::string(material) + "_boots", material),
                      std::string(material) + "_darker");
        EXPECT_EQ(TrimPalette("minecraft:golden_helmet", "gold"), "gold_darker");
        EXPECT_EQ(TrimPalette("minecraft:iron_helmet", "gold"), "gold");
        EXPECT_EQ(TrimPalette("minecraft:turtle_helmet", "emerald"), "emerald");
        EXPECT_EQ(TrimPalette("minecraft:chainmail_helmet", "iron"), "iron") << "in the icon";
        EXPECT_EQ(WornTrimPalette("minecraft:chainmail_helmet", "iron", false), "iron_darker");
        EXPECT_EQ(WornTrimPalette("minecraft:chainmail_helmet", "iron", true), "iron") << "in Java";
        EXPECT_EQ(WornTrimPalette("minecraft:diamond_helmet", "diamond", false), "diamond_darker");
    }

    TEST(ArmorTrim, PicturesFollowThePiece) {
        EXPECT_EQ(ui::WornTrim("coast", 0), "textures/trims/coast");
        EXPECT_EQ(ui::WornTrim("coast", 2), "textures/trims/coast_leggings");
        EXPECT_EQ(ui::IconTrim("minecraft:golden_boots"), "textures/trims/items/boots_trim");
        EXPECT_EQ(ui::IconTrim("minecraft:elytra"), "");
    }

    TEST(ArmorTrim, GreyStepsBecomeTheColoursOfThePalette) {
        const Pixel odd{1, 2, 3, 255};
        Texture armor = Image(4, {kIron, kIron, kClear, kIron});
        ui::PaintTrim(armor, "trim", "diamond", Pictures({{"trim", Image(4, {kLight, kClear, kDark, odd})}}));
        EXPECT_EQ(At(armor, 0), kLightColor);
        EXPECT_EQ(At(armor, 1), kIron) << "the armour shows where the trim is empty";
        EXPECT_EQ(At(armor, 2), kDarkColor) << "a trim can go past the armour";
        EXPECT_EQ(At(armor, 3), odd);
    }

    TEST(ArmorTrim, PicturesOfOtherSizesFit) {
        Texture armor = Image(4, {kIron, kIron, kIron, kIron, kIron, kIron, kIron, kIron});
        ui::PaintTrim(armor, "trim", "diamond", Pictures({{"trim", Image(2, {kLight, kClear})}}));
        EXPECT_EQ(armor.width, 4);
        EXPECT_EQ(At(armor, 1, 1), kLightColor);
        EXPECT_EQ(At(armor, 2, 1), kIron);

        armor = Image(1, {kIron});
        ui::PaintTrim(armor, "trim", "diamond", Pictures({{"trim", Image(2, {kLight, kClear})}}));
        ASSERT_EQ(armor.width, 2) << "a finer trim keeps its detail";
        EXPECT_EQ(At(armor, 0), kLightColor);
        EXPECT_EQ(At(armor, 1), kIron);
    }

    TEST(ArmorTrim, AMissingPictureLeavesTheArmour) {
        Texture armor = Image(1, {kIron});
        ui::PaintTrim(armor, "nothing", "diamond", Pictures({}));
        ui::PaintTrim(armor, "trim", "nothing", Pictures({{"trim", Image(1, {kLight})}}));
        EXPECT_EQ(At(armor, 0), kIron);
    }

    TEST(ArmorTrim, TheTagKeepsItsOtherEntries) {
        nbt::Value root = nbt::Value::Make(nbt::Compound);
        root.SetInt("Damage", 5);
        root.SetString("server:owner", "kept");
        std::vector<uint8_t> bytes;
        nbt::Write(root, nbt::Encoding::LittleEndian, bytes);
        ASSERT_TRUE(SetItemNbtTrim(bytes, {"gold", "spire"}));
        ASSERT_TRUE(SetItemNbtTrim(bytes, {"iron", "spire"})) << "a new trim replaces the old one";
        const auto info = ParseItemNbt(bytes);
        EXPECT_EQ(info.trim, (ArmorTrim{"iron", "spire"}));
        EXPECT_EQ(info.damage, 5);
        EXPECT_EQ(info.tagCount, 3);

        std::vector<uint8_t> empty;
        ASSERT_TRUE(SetItemNbtTrim(empty, {"iron", "spire"}));
        EXPECT_EQ(ParseItemNbt(empty).trim.pattern, "spire");
        std::vector<uint8_t> broken{10, 0};
        EXPECT_FALSE(SetItemNbtTrim(broken, {"iron", "spire"}));
        EXPECT_EQ(broken.size(), 2u);
    }

    TEST(ArmorTrim, IconsOfTrimmedArmourAreTheirOwn) {
        ui::HudItem plain{.name = "minecraft:iron_helmet", .count = 1};
        ui::HudItem trimmed = plain;
        trimmed.trim = {"iron", "coast"};
        EXPECT_NE(plain, trimmed);
        EXPECT_EQ(trimmed.Key(), plain.Key() + "!trim=iron_darker");
    }

    TEST(ItemIcons, LoadedCrossbowsLookDifferent) {
        ui::HudItem empty{.name = "minecraft:crossbow", .count = 1}, arrow = empty, rocket = empty;
        arrow.crossbow.projectile = CrossbowState::Projectile::Arrow;
        rocket.crossbow.projectile = CrossbowState::Projectile::Rocket;
        EXPECT_EQ(arrow.Key(), empty.Key() + "!loaded=arrow");
        EXPECT_EQ(rocket.Key(), empty.Key() + "!loaded=rocket");
    }
}
