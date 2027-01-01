#include "world/container/ContainerKind.hpp"

#include "world/level/block/BlockCatalog.hpp"

#include <algorithm>
#include <utility>

namespace perlin::server::container {
    bool ShulkerItem(int16_t item) {
        const auto* def = BlockCatalog::Instance().ItemById(item);
        return def && ShulkerName(def->name);
    }

    int KindOf(const std::string& blockName) {
        std::string_view name = blockName;
        if (!name.starts_with("minecraft:")) {
            const auto* item = BlockCatalog::Instance().ItemByName(blockName);
            return item && item->block && item->custom && item->custom->base == "minecraft:barrel" ? Barrel
                                                                                                   : None;
        }
        name.remove_prefix(10);
        if (ShulkerName(name))
            return Shulker;
        static constexpr std::pair<std::string_view, Kind> kNames[] = {{"chest", Chest},
                                                                       {"trapped_chest", Chest},
                                                                       {"barrel", Barrel},
                                                                       {"ender_chest", EnderChest},
                                                                       {"furnace", Furnace},
                                                                       {"lit_furnace", Furnace},
                                                                       {"blast_furnace", BlastFurnace},
                                                                       {"lit_blast_furnace", BlastFurnace},
                                                                       {"smoker", Smoker},
                                                                       {"lit_smoker", Smoker},
                                                                       {"crafting_table", Workbench},
                                                                       {"stonecutter_block", Stonecutter},
                                                                       {"stonecutter", Stonecutter},
                                                                       {"smithing_table", SmithingTable},
                                                                       {"grindstone", Grindstone},
                                                                       {"loom", Loom},
                                                                       {"cartography_table", Cartography},
                                                                       {"anvil", Anvil},
                                                                       {"chipped_anvil", Anvil},
                                                                       {"damaged_anvil", Anvil},
                                                                       {"enchanting_table", Enchanting},
                                                                       {"brewing_stand", BrewingStand},
                                                                       {"campfire", Campfire},
                                                                       {"soul_campfire", Campfire},
                                                                       {"crafter", Crafter},
                                                                       {"beacon", Beacon},
                                                                       {"hopper", Hopper},
                                                                       {"dropper", Dropper},
                                                                       {"dispenser", Dispenser}};
        const auto it = std::ranges::find(kNames, name, &std::pair<std::string_view, Kind>::first);
        return it == std::end(kNames) ? None : it->second;
    }
}
