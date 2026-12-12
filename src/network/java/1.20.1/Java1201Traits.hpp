#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace perlin::java::v763 {
    using Bounds = std::array<double, 6>;

    struct ShapeSlice {
        uint16_t first;
        uint16_t count;
    };

    enum class Contact : uint8_t {
        Normal,
        Air,
        Slime,
        Honey,
        SoulSand,
        Web,
        Climbable,
        Scaffolding,
        ScaffoldingBase,
        PowderSnow,
        BerryBush,
        BubbleUp,
        BubbleDown,
        Fence,
        Ice,
        LilyPad,
        Bed
    };

    struct BlockTraits {
        ShapeSlice collision;
        ShapeSlice outline;
        Contact contact;
        uint8_t fluid;
        uint8_t depth;
        float fluidHeight;
        float friction;
        float speed;
        float jump;
        float hardness;
        float offsetXZ;
        float offsetY;
        bool solid;
        bool full;
        bool requiresTool;
    };

    struct ItemTraits {
        uint8_t stackLimit;
        uint16_t durability;
        uint32_t useTicks;
        bool edible;
        bool alwaysEdible;
    };

    struct EntitySize {
        float width;
        float height;
    };

    const BlockTraits* Properties(uint32_t state);
    bool Suffocates(uint32_t state);
    std::span<const Bounds> Boxes(ShapeSlice slice);
    std::array<double, 3> BlockOffset(const BlockTraits& block, int x, int z);
    uint32_t MapPixel(uint8_t color);
    const ItemTraits* ItemProperties(uint32_t item);
    const EntitySize* DimensionsForEntity(uint32_t type);
}
