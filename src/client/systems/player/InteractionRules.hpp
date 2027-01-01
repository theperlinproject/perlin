#pragma once
#include "util/Strings.hpp"
#include "world/item/Items.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

namespace perlin::interaction {
    constexpr bool RepeatsAirUse(std::string_view item) {
        return items::find(item).repeatsAirUse;
    }

    // A trident leaves the hand at the end of its own animation.
    constexpr bool ThrowSwingsArm(std::string_view item) {
        return item == "minecraft:fishing_rod" || (item != "minecraft:trident" && RepeatsAirUse(item));
    }

    inline bool ListsDestroyableBlock(std::span<const std::string> canDestroy, std::string_view blockName) {
        const auto block = str::StripNamespace(blockName);
        for (const auto& entry : canDestroy)
            if (str::StripNamespace(entry) == block)
                return true;
        return false;
    }
}

namespace perlin::frame {
    // Boats and minecarts are ridden or opened. The server decides which.
    inline bool VehicleTakesUse(std::string_view type) {
        static constexpr std::string_view kVehicles[] = {
            "minecraft:cushion", "minecraft:minecart", "minecraft:chest_minecart",
            "minecraft:hopper_minecart", "minecraft:command_block_minecart"};
        const auto name = str::StripAnyNamespace(type);
        return name.contains("boat") || name.contains("raft") || std::ranges::contains(kVehicles, type);
    }

    inline bool TakesItemUse(std::string_view type) {
        static constexpr std::string_view kMounts[] = {
            "minecraft:horse",          "minecraft:donkey",       "minecraft:mule", "minecraft:camel",
            "minecraft:skeleton_horse", "minecraft:zombie_horse", "minecraft:pig",  "minecraft:strider"};
        return VehicleTakesUse(type) || std::ranges::contains(kMounts, type);
    }

    inline bool InteractionTakesUse(std::string_view type, bool food) {
        if (TakesItemUse(type))
            return true;
        static constexpr std::string_view kUseTargets[] = {"minecraft:villager", "minecraft:villager_v2",
                                                           "minecraft:wandering_trader", "minecraft:npc",
                                                           "minecraft:armor_stand"};
        for (std::string_view target : kUseTargets)
            if (type == target)
                return true;
        // Animals are fed. Nobody else keeps the food from being eaten.
        static constexpr std::string_view kFed[] = {"minecraft:armadillo",
                                                    "minecraft:axolotl",
                                                    "minecraft:bee",
                                                    "minecraft:cat",
                                                    "minecraft:chicken",
                                                    "minecraft:cow",
                                                    "minecraft:dolphin",
                                                    "minecraft:fox",
                                                    "minecraft:frog",
                                                    "minecraft:goat",
                                                    "minecraft:happy_ghast",
                                                    "minecraft:hoglin",
                                                    "minecraft:llama",
                                                    "minecraft:mooshroom",
                                                    "minecraft:nautilus",
                                                    "minecraft:ocelot",
                                                    "minecraft:panda",
                                                    "minecraft:parrot",
                                                    "minecraft:rabbit",
                                                    "minecraft:sheep",
                                                    "minecraft:sniffer",
                                                    "minecraft:trader_llama",
                                                    "minecraft:turtle",
                                                    "minecraft:wolf",
                                                    "minecraft:zombie_villager",
                                                    "minecraft:zombie_villager_v2"};
        return food && std::ranges::contains(kFed, type);
    }

    inline bool IsInteractable(std::string_view type) {
        static constexpr std::string_view kInert[] = {"minecraft:item",
                                                      "minecraft:xp_orb",
                                                      "minecraft:arrow",
                                                      "minecraft:snowball",
                                                      "minecraft:egg",
                                                      "minecraft:ender_pearl",
                                                      "minecraft:fireball",
                                                      "minecraft:small_fireball",
                                                      "minecraft:thrown_trident",
                                                      "minecraft:splash_potion",
                                                      "minecraft:lingering_potion",
                                                      "minecraft:xp_bottle",
                                                      "minecraft:fishing_hook",
                                                      "minecraft:lightning_bolt",
                                                      "minecraft:area_effect_cloud",
                                                      "minecraft:falling_block",
                                                      "minecraft:tnt"};
        for (std::string_view inert : kInert)
            if (type == inert)
                return false;
        return !type.empty();
    }
}
