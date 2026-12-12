#pragma once
#include "network/java/JavaProtocol.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
namespace perlin::java {
    inline bool SkipNbtPayload(Reader& in, uint8_t type, int depth, size_t& budget) {
        if (depth > 32 || budget == 0 || !in.ok)
            return false;
        --budget;
        switch (type) {
        case 1:
            in.Raw(1);
            break;
        case 2:
            in.Raw(2);
            break;
        case 3:
        case 5:
            in.Raw(4);
            break;
        case 4:
        case 6:
            in.Raw(8);
            break;
        case 7:
        case 11:
        case 12: {
            auto n = in.U32();
            size_t stride = type == 7 ? 1 : type == 11 ? 4 : 8;
            if (n > in.Remaining() / stride)
                return false;
            in.Raw(size_t(n) * stride);
            break;
        }
        case 8:
            in.Raw(in.U16());
            break;
        case 9: {
            auto t = in.U8();
            auto n = in.U32();
            if (n > budget || t > 12 || (!t && n))
                return false;
            for (uint32_t i = 0; i < n; i++)
                if (!SkipNbtPayload(in, t, depth + 1, budget))
                    return false;
            break;
        }
        case 10: {
            for (;;) {
                auto t = in.U8();
                if (!in.ok)
                    return false;
                if (!t)
                    break;
                in.Raw(in.U16());
                if (!SkipNbtPayload(in, t, depth + 1, budget))
                    return false;
            }
            break;
        }
        default:
            return false;
        }
        return in.ok;
    }
    struct Slot {
        int id = -1, count = 0, damage = 0;
        Bytes encoded;
        bool operator==(const Slot&) const = default;
    };
    inline bool ReadSlot(Reader& in, Slot& slot) {
        auto begin = in.at;
        slot = {};
        slot.id = static_cast<int16_t>(in.U16());
        if (slot.id < -1)
            return false;
        if (slot.id != -1) {
            slot.count = in.U8();
            if (slot.count > 127)
                return false;
            slot.damage = in.U16();
            auto t = in.U8();
            if (t) {
                if (t != 10)
                    return false;
                in.Raw(in.U16());
                size_t budget = 100000;
                if (!SkipNbtPayload(in, t, 0, budget))
                    return false;
            }
        }
        if (!in.ok)
            return false;
        auto b = in.data.subspan(begin, in.at - begin);
        slot.encoded.assign(b.begin(), b.end());
        return true;
    }
    struct SlotDetails {
        std::string name;
        std::vector<std::string> lore, canDestroy;
        std::vector<std::pair<int, int>> enchants;
        int32_t color = -1;
    };
    inline std::string NbtString(Reader& in) {
        auto bytes = in.Raw(in.U16());
        return std::string(bytes.begin(), bytes.end());
    }
    inline SlotDetails DescribeSlot(const Slot& slot) {
        SlotDetails result;
        if (slot.encoded.size() <= 5)
            return result;
        Reader in{std::span<const uint8_t>(slot.encoded).subspan(5)};
        if (in.U8() != 10)
            return result;
        NbtString(in);
        size_t budget = 100000;
        while (in.ok && budget) {
            const auto t = in.U8();
            if (!t)
                break;
            const auto key = NbtString(in);
            --budget;
            if (t == 10 && key == "display") {
                while (in.ok && budget) {
                    const auto type = in.U8();
                    if (!type)
                        break;
                    const auto name = NbtString(in);
                    --budget;
                    if (type == 8 && name == "Name")
                        result.name = NbtString(in);
                    else if (type == 3 && name == "color")
                        result.color = static_cast<int32_t>(in.U32());
                    else if (type == 9 && name == "Lore") {
                        auto element = in.U8();
                        auto n = in.U32();
                        if (n > budget)
                            return {};
                        for (uint32_t i = 0; i < n && in.ok; i++) {
                            if (element == 8) {
                                auto text = NbtString(in);
                                --budget;
                                if (result.lore.size() < 128)
                                    result.lore.push_back(std::move(text));
                            } else if (!SkipNbtPayload(in, element, 2, budget))
                                return {};
                        }
                    } else if (!SkipNbtPayload(in, type, 2, budget))
                        return {};
                }
            } else if (t == 9 && key == "CanDestroy") {
                const auto kind = in.U8();
                const auto n = in.U32();
                if (n > budget)
                    return {};
                for (uint32_t i = 0; i < n && in.ok; ++i) {
                    if (kind == 8) {
                        auto block = NbtString(in);
                        --budget;
                        if (result.canDestroy.size() < 256)
                            result.canDestroy.push_back(std::move(block));
                    } else if (!SkipNbtPayload(in, kind, 1, budget))
                        return {};
                }
            } else if (t == 9 && (key == "ench" || key == "StoredEnchantments")) {
                auto type = in.U8();
                auto n = in.U32();
                if (n > budget)
                    return {};
                for (uint32_t i = 0; i < n && in.ok; i++) {
                    if (type != 10) {
                        if (!SkipNbtPayload(in, type, 1, budget))
                            return {};
                        continue;
                    }
                    int id = -1, level = 0;
                    while (in.ok && budget) {
                        auto kind = in.U8();
                        if (!kind)
                            break;
                        auto name = NbtString(in);
                        --budget;
                        if (kind == 2 && name == "id")
                            id = static_cast<int16_t>(in.U16());
                        else if (kind == 2 && name == "lvl")
                            level = static_cast<int16_t>(in.U16());
                        else if (!SkipNbtPayload(in, kind, 3, budget))
                            return {};
                    }
                    if (id >= 0 && level > 0 && result.enchants.size() < 128)
                        result.enchants.emplace_back(id, level);
                }
            } else if (!SkipNbtPayload(in, t, 1, budget))
                return {};
        }
        return in.ok ? result : SlotDetails{};
    }
    inline std::string ItemName(int id, int damage) {
        if (id <= 0)
            return {};
        if (id == 373 && (damage & 0x4000))
            return "minecraft:splash_potion";
        if (id <= 197)
            return LegacyBlock(static_cast<uint16_t>((id << 4) | (damage & 15)));
        static constexpr std::string_view items[] = {"iron_shovel",
                                                     "iron_pickaxe",
                                                     "iron_axe",
                                                     "flint_and_steel",
                                                     "apple",
                                                     "bow",
                                                     "arrow",
                                                     "coal",
                                                     "diamond",
                                                     "iron_ingot",
                                                     "gold_ingot",
                                                     "iron_sword",
                                                     "wooden_sword",
                                                     "wooden_shovel",
                                                     "wooden_pickaxe",
                                                     "wooden_axe",
                                                     "stone_sword",
                                                     "stone_shovel",
                                                     "stone_pickaxe",
                                                     "stone_axe",
                                                     "diamond_sword",
                                                     "diamond_shovel",
                                                     "diamond_pickaxe",
                                                     "diamond_axe",
                                                     "stick",
                                                     "bowl",
                                                     "mushroom_stew",
                                                     "golden_sword",
                                                     "golden_shovel",
                                                     "golden_pickaxe",
                                                     "golden_axe",
                                                     "string",
                                                     "feather",
                                                     "gunpowder",
                                                     "wooden_hoe",
                                                     "stone_hoe",
                                                     "iron_hoe",
                                                     "diamond_hoe",
                                                     "golden_hoe",
                                                     "wheat_seeds",
                                                     "wheat",
                                                     "bread",
                                                     "leather_helmet",
                                                     "leather_chestplate",
                                                     "leather_leggings",
                                                     "leather_boots",
                                                     "chainmail_helmet",
                                                     "chainmail_chestplate",
                                                     "chainmail_leggings",
                                                     "chainmail_boots",
                                                     "iron_helmet",
                                                     "iron_chestplate",
                                                     "iron_leggings",
                                                     "iron_boots",
                                                     "diamond_helmet",
                                                     "diamond_chestplate",
                                                     "diamond_leggings",
                                                     "diamond_boots",
                                                     "golden_helmet",
                                                     "golden_chestplate",
                                                     "golden_leggings",
                                                     "golden_boots",
                                                     "flint",
                                                     "porkchop",
                                                     "cooked_porkchop",
                                                     "painting",
                                                     "golden_apple",
                                                     "sign",
                                                     "wooden_door",
                                                     "bucket",
                                                     "water_bucket",
                                                     "lava_bucket",
                                                     "minecart",
                                                     "saddle",
                                                     "iron_door",
                                                     "redstone",
                                                     "snowball",
                                                     "oak_boat",
                                                     "leather",
                                                     "milk_bucket",
                                                     "brick",
                                                     "clay_ball",
                                                     "sugar_cane",
                                                     "paper",
                                                     "book",
                                                     "slime_ball",
                                                     "chest_minecart",
                                                     "furnace_minecart",
                                                     "egg",
                                                     "compass",
                                                     "fishing_rod",
                                                     "clock",
                                                     "glowstone_dust",
                                                     "fish",
                                                     "cooked_fish",
                                                     "dye",
                                                     "bone",
                                                     "sugar",
                                                     "cake",
                                                     "bed",
                                                     "repeater",
                                                     "cookie",
                                                     "filled_map",
                                                     "shears",
                                                     "melon_slice",
                                                     "pumpkin_seeds",
                                                     "melon_seeds",
                                                     "beef",
                                                     "cooked_beef",
                                                     "chicken",
                                                     "cooked_chicken",
                                                     "rotten_flesh",
                                                     "ender_pearl",
                                                     "blaze_rod",
                                                     "ghast_tear",
                                                     "gold_nugget",
                                                     "nether_wart",
                                                     "potion",
                                                     "glass_bottle",
                                                     "spider_eye",
                                                     "fermented_spider_eye",
                                                     "blaze_powder",
                                                     "magma_cream",
                                                     "brewing_stand",
                                                     "cauldron",
                                                     "ender_eye",
                                                     "glistering_melon_slice",
                                                     "spawn_egg",
                                                     "experience_bottle",
                                                     "fire_charge",
                                                     "writable_book",
                                                     "written_book",
                                                     "emerald",
                                                     "item_frame",
                                                     "flower_pot",
                                                     "carrot",
                                                     "potato",
                                                     "baked_potato",
                                                     "poisonous_potato",
                                                     "map",
                                                     "golden_carrot",
                                                     "skull",
                                                     "carrot_on_a_stick",
                                                     "nether_star",
                                                     "pumpkin_pie",
                                                     "firework_rocket",
                                                     "firework_star",
                                                     "enchanted_book",
                                                     "comparator",
                                                     "netherbrick",
                                                     "quartz",
                                                     "tnt_minecart",
                                                     "hopper_minecart",
                                                     "prismarine_shard",
                                                     "prismarine_crystals",
                                                     "rabbit",
                                                     "cooked_rabbit",
                                                     "rabbit_stew",
                                                     "rabbit_foot",
                                                     "rabbit_hide",
                                                     "armor_stand",
                                                     "iron_horse_armor",
                                                     "golden_horse_armor",
                                                     "diamond_horse_armor",
                                                     "lead",
                                                     "name_tag",
                                                     "command_block_minecart",
                                                     "mutton",
                                                     "cooked_mutton",
                                                     "banner"};
        if (id == 349) {
            static constexpr std::string_view fish[] = {"cod", "salmon", "tropical_fish", "pufferfish"};
            if (damage >= 0 && damage < 4)
                return "minecraft:" + std::string(fish[damage]);
        }
        if (id == 350)
            return damage == 1 ? "minecraft:cooked_salmon" : "minecraft:cooked_cod";
        if (id == 351) {
            static constexpr std::string_view dyes[] = {
                "ink_sac",        "red_dye",        "green_dye",  "cocoa_beans", "lapis_lazuli", "purple_dye",
                "cyan_dye",       "light_gray_dye", "gray_dye",   "pink_dye",    "lime_dye",     "yellow_dye",
                "light_blue_dye", "magenta_dye",    "orange_dye", "bone_meal"};
            if (damage >= 0 && damage < 16)
                return "minecraft:" + std::string(dyes[damage]);
        }
        if (id == 397) {
            static constexpr std::string_view heads[] = {"skeleton_skull", "wither_skeleton_skull",
                                                         "zombie_head", "player_head", "creeper_head"};
            if (damage >= 0 && damage < 5)
                return "minecraft:" + std::string(heads[damage]);
        }
        if (id >= 427 && id <= 431) {
            static constexpr std::string_view doors[] = {"spruce_door", "birch_door", "jungle_door",
                                                         "acacia_door", "dark_oak_door"};
            return "minecraft:" + std::string(doors[id - 427]);
        }
        if (id >= 2256 && id <= 2267) {
            static constexpr std::string_view discs[] = {"13",      "cat",  "blocks", "chirp", "far", "mall",
                                                         "mellohi", "stal", "strad",  "ward",  "11",  "wait"};
            return "minecraft:music_disc_" + std::string(discs[id - 2256]);
        }
        if (id == 263 && damage == 1)
            return "minecraft:charcoal";
        if (id == 322 && damage == 1)
            return "minecraft:enchanted_golden_apple";
        if (id >= 256 && size_t(id - 256) < std::size(items))
            return "minecraft:" + std::string(items[id - 256]);
        return {};
    }
}
