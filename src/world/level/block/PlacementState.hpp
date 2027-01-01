#pragma once

#include "world/movement/PlayerPhysics.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace perlin {
    class BlockRegistry;

    using BlockCell = std::array<int, 3>;

    // The face a block is placed against, where it was clicked and how the player looks.
    struct PlacementAim {
        int face = 1;
        double clickY = 0.5;
        float yaw = 0;
        // The player's feet, seen from the middle of the floor of the placed cell. Too far away to look
        // down or up at it unless told otherwise.
        std::array<double, 3> feet{0, 0, -3};
        std::optional<uint16_t> support = std::nullopt;
    };

    // The other half of a door, a tall plant or a bed, seen from one half.
    struct OtherHalf {
        BlockCell offset{};
        uint16_t block = 0;
    };

    // What the rules read of the level around a click.
    struct PlacementLevel {
        // Nothing where the level is not loaded.
        std::function<std::optional<uint16_t>(BlockCell)> block;
        std::function<std::span<const physics::Box>(uint16_t)> shape;
        std::function<bool(BlockCell)> water;
    };

    struct PlacementClick {
        BlockCell cell{};
        int face = 1;
        double height = 0.5;
        float yaw = 0;
        std::array<double, 3> feet{};
        bool sneaking = false;
    };

    struct PlacedBlock {
        BlockCell cell{};
        uint16_t block = 0;
    };

    // What the client knows of a placement before the server answers.
    struct PlacementPlan {
        // There is no room for the block, or nothing that holds it.
        bool refused = false;
        BlockCell cell{};
        // The placed block first, then what changes with it. Empty when only the server knows.
        std::vector<PlacedBlock> blocks;
        // The prefix of blocks placed or replaced by the click itself.
        size_t placedCount = 0;
    };

    // Whether a placed block takes the cell of this one: air, water, grass, snow that is not a whole
    // block high.
    bool MakesRoom(const BlockRegistry& registry, uint16_t block);
    // The block that an item without a block of its own places, 0 when it places none.
    uint16_t BlockOfItem(BlockRegistry& registry, std::string_view item);
    // `held` is the block of the item in the hand.
    PlacementPlan PlanPlacement(BlockRegistry& registry, uint16_t held, const PlacementClick& click,
                                const PlacementLevel& level);

    // The states a block takes when it is placed, as the client predicts them.
    uint16_t OrientedState(BlockRegistry& registry, uint16_t base, const PlacementAim& aim);
    // The horizontal face towards which a player with this yaw looks.
    int Looking(float yaw);
    std::optional<OtherHalf> OtherHalfOf(BlockRegistry& registry, uint16_t block);
    // Only the lower half of a door knows whether it is open, so the rest of the state may differ.
    bool IsOtherHalf(const BlockRegistry& registry, uint16_t block, const OtherHalf& half);

    // Whether redstone dust runs to this block, which lies on this side of it (2 to 5: north, south,
    // west, east).
    bool LeadsRedstoneWire(const BlockRegistry& registry, uint16_t block, int side);
}
