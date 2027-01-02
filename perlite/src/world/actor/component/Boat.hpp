#pragma once
#include "world/inventory/Inventory.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace perlin::server::actor {
    struct Boat {
        std::string item;
        uint64_t driver = 0;
        // Bedrock health units: an attack adds ten times its damage, and it decays by one each tick.
        float damage = 0.0f;
        // Bedrock sends these as HurtTime, HurtDirection and Health (the integrity, 40 down to 0).
        int hurtTime = 0;
        int hurtDirection = 0;
        // The storage of a chest boat, 27 slots.
        std::array<ItemStack, 27> slots{};
    };

    inline int boatVariant(std::string_view name) {
        if (!name.starts_with("minecraft:"))
            return -1;
        name.remove_prefix(10);
        if (name == "boat" || name == "chest_boat")
            return 0;
        if (name == "bamboo_raft" || name == "bamboo_chest_raft")
            return 7;
        if (name.ends_with("_chest_boat"))
            name.remove_suffix(11);
        else if (name.ends_with("_boat"))
            name.remove_suffix(5);
        else
            return -1;
        constexpr std::string_view woods[] = {"oak", "spruce", "birch", "jungle", "acacia", "dark_oak",
                                              "mangrove", "", "cherry", "pale_oak", "poplar"};
        for (int i = 0; i < 11; ++i)
            if (!name.empty() && woods[i] == name)
                return i;
        return -1;
    }
}
