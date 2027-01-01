#pragma once
#include "world/inventory/Inventory.hpp"
#include "world/level/BlockPos.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace perlin::server {
    // The items and the progress that a block keeps.
    // What a beacon stands on and the effects it gives.
    struct BeaconPowers {
        int layers = 0, primary = 0, secondary = 0;
    };

    struct BlockContainer {
        BlockPos at;
        int kind = 0;
        std::vector<ItemStack> slots;
        int burn = 0, burnMax = 0, cook = 0;
        std::array<int, 4> timers{}; // a campfire's cooking spots
        int transferCooldown = 0, triggerDelay = 0;
        uint16_t crafterDisabled = 0;
        int crafterAnimation = 0;
        ItemStack boxItem;               // a shulker box as an item, without what is in it
        int facing = 1;                  // the face a shulker box opens to
        bool lidOpen = false;            // someone looks into the shulker box
        int lidTicks = 0;                // how far its lid is up, of ten
        std::optional<BlockPos> partner; // the other half of a double chest
        bool leads = false;              // the half whose items come first
        BeaconPowers beacon;
        std::string modData;
    };
}
