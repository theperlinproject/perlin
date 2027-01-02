#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>

namespace perlin::server {
    // What a block does by itself. Worked out from its name and states the first time it is met.
    struct BlockRules {
        enum class Fluid : uint8_t { None, Water, Lava };

        // How fences, panes and walls treat the block.
        enum class Joint : uint8_t {
            None,
            Sturdy,  // everything joins it
            Refused, // full, but nothing joins it: leaves, pumpkins, shulker boxes
            Pane,
            WoodFence,
            NetherFence,
            Wall,
            Gate,
            WallTop // above a wall it keeps the wall's post
        };

        // What a random tick does.
        enum class Growth : uint8_t {
            None,
            Crop,
            Pitcher,
            Stem,
            Farmland,
            Sapling,
            Grass,
            Mycelium,
            Reeds,
            Cactus,
            Leaves,
            Berry,
            Wart,
            Cocoa,
            Copper,
            Budding,
            Kelp,
            WetSponge
        };

        // What the block needs to stay where it is.
        enum class Footing : uint8_t {
            Anywhere,
            Clinging, // vines, lichen, cocoa
            Torch,
            Hanging, // ladders, wall signs and banners
            Shelf,   // shelf mushrooms
            Button,
            Farmland,
            Carpet,
            Rail,
            Floor,
            Wart,
            Lantern
        };

        enum Trait : uint32_t {
            Washable = 1 << 0, // a fluid flows over it
            Replaceable = 1 << 1,
            Fire = 1 << 2,
            SoulFire = 1 << 3,
            Soul = 1 << 4,         // fire on it is soul fire
            BurnsForever = 1 << 5, // fire on it never goes out
            Dirt = 1 << 6,
            StemGround = 1 << 7, // a melon or pumpkin can lie on it
            TreeGround = 1 << 8,
            TreeRoom = 1 << 9, // a growing trunk takes its place
            Log = 1 << 10,
            LightPasses = 1 << 11, // grass lives under it
            Tnt = 1 << 12,
            Bedrock = 1 << 13,
            TurnsToDirt = 1 << 14, // under a tree
            SupportsLeaves = 1 << 15,
            MarksLeaves = 1 << 16,
            Sponge = 1 << 17,
            Obsidian = 1 << 18,
            NetherPortal = 1 << 19
        };

        bool Is(Trait trait) const {
            return (traits & trait) != 0;
        }

        Fluid fluid = Fluid::None;
        int8_t fluidDepth = 0; // 0 source, 1..7 flowing, 8 and up falling
        Joint joint = Joint::None;
        Growth growth = Growth::None;
        uint8_t emission = 0;
        Footing footing = Footing::Anywhere;
        int8_t fireSpread = 0; // how readily fire reaches the air next to it
        int8_t burnChance = 0; // how readily it burns away
        int8_t container = -1; // container::Kind of the block
        uint8_t closedFaces = 0;
        bool holdsWater = false;
        bool flowing = false;
        bool known = false;
        uint32_t traits = 0;
    };

    class BlockRuleTable {
    public:
        const BlockRules& operator[](uint16_t block) const {
            auto& page = pages[block / kPage];
            if (!page)
                page = std::make_unique<Page>();
            BlockRules& rules = (*page)[block % kPage];
            if (!rules.known)
                rules = Resolve(block);
            return rules;
        }

    private:
        static BlockRules Resolve(uint16_t block);

        // A world has few of the 65536 blocks.
        static constexpr size_t kPage = 256;
        using Page = std::array<BlockRules, kPage>;
        mutable std::array<std::unique_ptr<Page>, 0x10000 / kPage> pages;
    };
}
